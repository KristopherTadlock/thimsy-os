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

// Game Settings > Move ES-DE to microSD and Move Emulator Files to microSD. Each asks first, then
// moves the files to the card behind the progress modal (fileCopyStart, kind 3 and 4): every file is
// copied unless the card already has it, the program is set to use the card, and the internal
// originals are deleted. One the card already had stays as it is; the internal copy goes to
// Internal storage/Nano Backup, and the user then picks Keep Files, Delete Internal Copies or
// Overwrite on SD Card (kind 5). From then on the card is the only copy.
// Setup runs the same moves without asking (mSdMoveAuto, NanoBiosUi.cpp): only an emulator or an
// ES-DE folder that has files is moved, the card's copy wins a clash and the internal one is deleted.
//
//   <card>/ES-DE                         the ES-DE folder (NanoEsdeStore.cpp): ES-DE's own files,
//                                        Nano's favourites/hidden games/titles/metadata in its
//                                        gamelists, its collections, its covers and fan art
//   <card>/emulator_config/<emulator>    each emulator's settings, saves and states. Dolphin and hakuX
//                                        have no setting for their folders: links to the card replace them (hakuX's hard
//                                        disk stays on internal storage: only its save states are linked).

#define LOG_TAG "NanoMenu"

#include "NanoMenu.h"
#include "NanoAppFiles.h"
#include "NanoAtomicFile.h"
#include "NanoBiosUtil.h"
#include "NanoButtonLabels.h"
#include "NanoDsLayoutApply.h"
#include "NanoEmuSync.h"
#include "NanoEsdeSystemName.h"
#include "NanoHotkeys.h"
#include "NanoI18n.h"
#include "NanoJson.h"
#include "NanoPlatform.h"
#include "NanoScraper.h"
#include "NanoScrapeQueue.h"
#include "NanoSdAdopt.h"
#include "NanoSdMove.h"
#include "NanoSharedFiles.h"
#include "NanoMenuUtils.h"
#include "NanoRaConfig.h"
#include "platform/seams/Apps.h"
#include "platform/seams/FileOps.h"

#include <cutils/properties.h>
#include <utils/SystemClock.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <log/log.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <time.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <tinyxml2.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_set>

namespace android {

static const char* const kBackupRoot = appdef::kBackupRoot;
static const char* const kEsdeInternal = appdef::kEsdeInternal;
static const char* const kEsdeStage = "/data/system/nano_esde_stage";
static const char* const kEsdeStageMerged = "/data/system/nano_esde_stage_merged";
static const char* const kEsdeCardOrig = "/data/system/nano_esde_card_orig";   // what kEsdeStageMerged replaces

// The files under dir, relative to it.
static void sdListFiles(const std::string& dir, const std::string& rel, std::vector<std::string>* out) {
    DIR* d = opendir((rel.empty() ? dir : dir + "/" + rel).c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        const std::string r = rel.empty() ? n : rel + "/" + n;
        struct stat st;
        if (lstat((dir + "/" + r).c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) sdListFiles(dir, r, out);
        else if (S_ISREG(st.st_mode)) out->push_back(r);
    }
    closedir(d);
}
static const char* const kEmuSdProp = "persist.gammaos.nano.emu_sd";   // emulator files kept on the card: "1"
// The card adopted last. This, kEmuSdSkipProp, kEmuSdAdoptFailedProp and kEmuSdAppWinsProp name a card by
// its id and serial (emusync::cardKey); builds before wrote the id alone. Compared with emusync::sameCard.
static const char* const kEmuSdCardProp = "persist.gammaos.nano.emu_sd_card";
static const char* const kEmuSdSkipProp = "sys.gammaos.nano.emu_sd_skip";   // a card left alone this boot (Not Now)
// A card whose adoption move failed: not adopted again until it comes in again or the next start.
static const char* const kEmuSdAdoptFailedProp = "sys.gammaos.nano.emu_sd_adopt_failed";
// The emulator groups the look after a game failed to move this boot ("1,4"), "all" when its move failed.
static const char* const kEmuSdFailedProp = "sys.gammaos.nano.emu_sd_failed";
// The groups whose new files the look after a game offered instead of moving (too big), this boot ("12").
static const char* const kEmuSdOfferedProp = "sys.gammaos.nano.emu_sd_offered";
// A card adopted with Keep This Device's: its files never synced go to the card until all have been.
static const char* const kEmuSdAppWinsProp = "persist.gammaos.nano.emu_sd_appwins";
// Held (exclusive) by a move of emulator files, shared by a settings sync: never both at once.
static const char* const kEmuMoveLock = "/data/system/nano_emu_move.lock";
// Keep ES-DE on the microSD card, chosen in setup: the card's id until Nano uses its ES-DE folder,
// "-" for none (or done), "" on a device set up before this was kept (esdeSdTick).
static const char* const kEsdeSdProp = "persist.gammaos.nano.esde_sd";
// The card whose ES-DE move esdeSdTick tried since it came in (tried again when it comes back).
static const char* const kEsdeSdTriedProp = "sys.gammaos.nano.esde_sd_tried";
// Held by a move of ES-DE, or while a card's ES-DE folder is taken into use: one Nano process at a time.
static const char* const kEsdeSdLock = "/data/system/nano_esde_sd.lock";
static const char* const kEsdePkg = "org.es_de.frontend";
static const char* const kPpssppPkg = "org.ppsspp.ppsspp";
static const char* const kPpssppMemstickFile = appdef::kPpssppMemstickFile;
static const char* const kFlycastPkg = "com.flycast.emulator";
static const char* const kFlycastPrefs = appdef::kFlycastPrefs;
static const char* const kFlycastDefHome = appdef::kFlycastDefHome;
static const char* const kMupenPkg = "org.mupen64plusae.v3.fzurita";
static const char* const kMupenPrefs = appdef::kMupenPrefs;
static const char* const kMupenInternalData = "/data/data/org.mupen64plusae.v3.fzurita/files/GameData";
static const char* const kArmsx2Pkg = "com.armsx2";
static const char* const kArmsx2Prefs = appdef::kArmsx2Prefs;
static const char* const kScummvmPkg = "org.scummvm.scummvm";
static const char* const kWatermelonPkg = "me.magnum.melondualds";
static const char* const kScummvmIni = appdef::kScummvmIni;
static const char* const kScummvmDefSaves = appdef::kScummvmDefSaves;
static const char* const kVita3kPkg = "org.vita3k.emulator";
static const char* const kVita3kConfig = appdef::kVita3kConfig;
static const char* const kVita3kDefPref = appdef::kVita3kDefPref;
static const char* const kDolphinPkg = "org.dolphinemu.dolphinemu";
static const char* const kDolphinUserDir = "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files";
static const char* const kAzaharPkg = "org.azahar_emu.azahar";
static const char* const kAzaharPrefs = appdef::kAzaharPrefs;
static const char* const kHakuxPkg = "com.rfandango.haku_x";
static const char* const kHakuxNative = "/data/data/com.rfandango.haku_x/files/native";
static const char* const kSeedlessPkg = "com.seedlessds.app";
static const char* const kSeedlessPrefs = appdef::kSeedlessPrefs;

enum { kGroupRetroArch = 0, kGroupPpsspp, kGroupFlycast, kGroupEsde, kGroupMupen,
       kGroupArmsx2, kGroupScummvm, kGroupVita3k, kGroupDolphin, kGroupAzahar, kGroupHakux, kGroupSeedless };

static const std::pair<int, const char*> kGroupPkg[] = {
    {kGroupRetroArch, "com.retroarch.aarch64"}, {kGroupPpsspp, kPpssppPkg}, {kGroupFlycast, kFlycastPkg},
    {kGroupMupen, kMupenPkg}, {kGroupArmsx2, kArmsx2Pkg},
    {kGroupScummvm, kScummvmPkg}, {kGroupVita3k, kVita3kPkg}, {kGroupDolphin, kDolphinPkg},
    {kGroupAzahar, kAzaharPkg}, {kGroupHakux, kHakuxPkg}, {kGroupSeedless, kSeedlessPkg}};

static const char* groupPkg(int group) {   // "" = no package of its own (ES-DE)
    for (const auto& gp : kGroupPkg) if (gp.first == group) return gp.second;
    return "";
}

static const char* groupName(int group) {   // the emulator, as the user knows it
    static const std::pair<int, const char*> kNames[] = {
        {kGroupRetroArch, "RetroArch"}, {kGroupPpsspp, "PPSSPP"}, {kGroupFlycast, "Flycast"},
        {kGroupEsde, "ES-DE"}, {kGroupMupen, "M64Plus FZ"}, {kGroupArmsx2, "ARMSX2"},
        {kGroupScummvm, "ScummVM"}, {kGroupVita3k, "Vita3K"}, {kGroupDolphin, "Dolphin"}, {kGroupAzahar, "Azahar"},
        {kGroupHakux, "hakuX"}, {kGroupSeedless, "SeedlessDS"}};
    for (const auto& gn : kNames) if (gn.first == group) return gn.second;
    return "?";
}

bool nanoNetBridgeCmd(const char* verb, const std::string& arg);   // NanoMenuSettings.cpp

static void sdMkdirs(const std::string& dir) {
    for (size_t i = 1; i <= dir.size(); i++)
        if ((i == dir.size() || dir[i] == '/') && !nanoscraper::isVolumeRoot(dir.substr(0, i)))
            ::mkdir(dir.substr(0, i).c_str(), 0775);
}

// No folder between base (itself not looked at) and path is a link: what is there is a folder, what is
// not there yet is fine. Root follows no link an app or another device left in one of these folders (a
// card of FAT or exFAT has none; ext4 and f2fs can).
static bool sdNoLinkUnder(const std::string& base, const std::string& path) {
    if (path.compare(0, base.size() + 1, base + "/") != 0) return false;
    for (size_t p = path.find('/', base.size() + 1); p != std::string::npos; p = path.find('/', p + 1)) {
        struct stat st;
        if (lstat(path.substr(0, p).c_str(), &st) != 0) return errno == ENOENT;
        if (!S_ISDIR(st.st_mode)) return false;
    }
    return true;
}

static void sdRemoveTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR* d = opendir(path.c_str())) {
            while (dirent* e = readdir(d))
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) sdRemoveTree(path + "/" + e->d_name);
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

// Removes the folders under dir (and dir) that hold nothing.
static bool sdPruneEmpty(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return false;
    bool empty = true;
    while (dirent* e = readdir(d)) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        const std::string full = dir + "/" + e->d_name;
        struct stat st;
        if (lstat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && sdPruneEmpty(full)) continue;
        empty = false;
    }
    closedir(d);
    return empty && rmdir(dir.c_str()) == 0;
}

bool sdReadFile(const std::string& path, std::string* out) {
    // Never through a link or from a FIFO (whose open would block); app files: appFileRead.
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 0 && st.st_size < 64 * 1024 * 1024;
    if (ok) {
        out->resize(st.st_size);
        size_t got = 0;
        while (got < out->size()) {   // FUSE (a card through /storage) returns short reads
            const ssize_t n = read(fd, &(*out)[got], out->size() - got);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            got += (size_t)n;
        }
        struct stat now;   // one written to meanwhile is not read whole
        ok = got == out->size() && fstat(fd, &now) == 0 && now.st_size == st.st_size;
    }
    close(fd);
    return ok;
}

// A card's file read again once when a read fails (FUSE, a slow card): a file that cannot be read
// is not shown to be damaged, so the move stops; only one read whole that holds nothing usable is
// set aside.
static bool sdReadFileTwice(const std::string& path, std::string* out) {
    return sdReadFile(path, out) || sdReadFile(path, out);
}

// The same for an ES-DE gamelist: true when it was read (parsed or not), false when it could not be.
static bool sdLoadXmlTwice(tinyxml2::XMLDocument& doc, const std::string& path) {
    for (int i = 0; i < 2; i++) {
        doc.Clear();
        const tinyxml2::XMLError e = doc.LoadFile(path.c_str());
        if (e != tinyxml2::XML_ERROR_FILE_NOT_FOUND && e != tinyxml2::XML_ERROR_FILE_COULD_NOT_BE_OPENED
            && e != tinyxml2::XML_ERROR_FILE_READ_ERROR)
            return true;
    }
    return false;
}

// The file whole or not at all (NanoSharedFiles.h: a card is a folder others write), its folders made.
static bool sdWriteFile(const std::string& path, const std::string& text, atomicfile::Sync sync = atomicfile::Sync::None) {
    sdMkdirs(path.substr(0, path.find_last_of('/')));
    return nanoshared::replaceFile(path, text, 0664, sync != atomicfile::Sync::None, sync == atomicfile::Sync::Folder);
}

// An app has a process (its package name, or a :name process of it).
bool sdPkgRunning(const std::string& pkg) {
    DIR* d = opendir("/proc");
    if (!d) return false;
    bool on = false;
    while (dirent* e = on ? nullptr : readdir(d)) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        char path[64];
        snprintf(path, sizeof path, "/proc/%s/cmdline", e->d_name);
        const int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        char buf[256];
        const ssize_t n = read(fd, buf, sizeof buf - 1);
        close(fd);
        if (n <= 0) continue;
        buf[n] = 0;
        on = strncmp(buf, pkg.c_str(), pkg.size()) == 0 && (buf[pkg.size()] == 0 || buf[pkg.size()] == ':');
    }
    closedir(d);
    return on;
}

// Stops an app that is running (one that is not needs nothing).
void sdStopIfRunning(const std::string& pkg) {
    if (sdPkgRunning(pkg)) nanoseam::apps::forceStopWithin(pkg, 15000);
}

// Runs a program without a shell and waits up to timeoutMs (then kills it); its standard output
// into *out when asked (up to 16 MB). The child gets no descriptors but 0-2. The exit status, or -1.
int runArgv(const std::vector<std::string>& args, std::string* out, int timeoutMs) {
    std::vector<char*> argv;
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    struct rlimit rl;   // read here: getrlimit is not async-signal-safe
    int maxFd = 1024;
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0)
        maxFd = rl.rlim_cur == RLIM_INFINITY ? 65536 : (int)std::min<rlim_t>(rl.rlim_cur, 65536);
    int pfd[2] = {-1, -1};
    if (out && pipe2(pfd, O_CLOEXEC) != 0) return -1;
    const pid_t pid = fork();
    if (pid < 0) {
        if (out) { close(pfd[0]); close(pfd[1]); }
        return -1;
    }
    if (pid == 0) {   // only async-signal-safe calls here
        // Not at the caller's priority: the render thread's real-time one stalls system_server.
        const sched_param sp = {};
        sched_setscheduler(0, SCHED_OTHER, &sp);
        setpriority(PRIO_PROCESS, 0, 0);
        const int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 2); }
        dup2(out ? pfd[1] : nul, 1);
        long r = -1;
#ifdef __NR_close_range
        r = syscall(__NR_close_range, 3u, ~0u, 0u);
#endif
        if (r != 0) for (int fd = 3; fd < maxFd; fd++) close(fd);
        execv(argv[0], argv.data());
        _exit(127);
    }
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const int64_t end = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000 + timeoutMs;
    auto left = [&]() {
        struct timespec n;
        clock_gettime(CLOCK_MONOTONIC, &n);
        return std::max<int64_t>(0, end - ((int64_t)n.tv_sec * 1000 + n.tv_nsec / 1000000));
    };
    bool timedOut = false;
    if (out) {
        close(pfd[1]);
        char buf[8192];
        for (;;) {
            struct pollfd pf = {pfd[0], POLLIN, 0};
            const int64_t ms = left();
            const int pr = ms > 0 ? poll(&pf, 1, (int)std::min<int64_t>(ms, 1000)) : 0;
            if (pr < 0 && errno == EINTR) continue;
            if (pr == 0) { if (left() == 0) { timedOut = true; break; } continue; }
            if (pr < 0) break;
            const ssize_t n = read(pfd[0], buf, sizeof(buf));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            if (out->size() < (16u << 20)) out->append(buf, (size_t)n);
        }
        close(pfd[0]);
    }
    int st = 0;
    for (;;) {
        const pid_t w = timedOut ? 0 : waitpid(pid, &st, WNOHANG);
        if (w == pid) break;
        if (w < 0 && errno != EINTR) return -1;
        if (timedOut || left() == 0) {   // too long: killed and reaped
            kill(pid, SIGKILL);
            while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
            ALOGW("runArgv: %s timed out", args.empty() ? "?" : args[0].c_str());
            return -1;
        }
        usleep(20000);
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

// Gives `path` (and everything under it, with recursive) the SELinux label of where it now is, as
// nano-144's restorecon calls did, through the platform's FileOps (OA-4; W39-SYNC035B): Android runs
// /system/bin/restorecon [-R] (-RD in an app's private data) with the same timeout; Linux has no
// labels and does nothing.
static void sdRelabel(const std::string& path, bool recursive, int timeoutMs) {
    nanoseam::fileops::Options o;
    o.timeoutMs = timeoutMs;
    (void)nanoseam::fileops::fixOwnership(path, nanoseam::fileops::Owner::Unchanged, recursive, o);
}

// Replaces a file in an app's private folder: owned like its folder, the old file's mode, the
// app's SELinux label, never written through a link (nanobios::appFileWrite). The app is stopped
// first (it rewrites its settings when it closes).
bool sdWriteAppFile(const std::string& path, const std::string& text) {
    return nanobios::appFileWrite(path, text, [](const std::vector<std::string>& a, std::string* o, int t) { return runArgv(a, o, t); });
}

// romseed53-7: makes it, as sdWriteAppFile does, only while neither it nor its .bak is there, up to the last step
// (nanobios::appFileCreate).
bool sdCreateAppFile(const std::string& path, const std::string& text) {
    return nanobios::appFileCreate(path, text, [](const std::vector<std::string>& a, std::string* o, int t) { return runArgv(a, o, t); });
}

// An app's SharedPreferences file as the app would load it: its backup when there is one (the
// file itself was being written when the app stopped). Read as nanobios::appFileRead does.
bool sdReadPrefs(const std::string& path, std::string* out) { return nanobios::appPrefsRead(path, out); }

// The same to change one setting in: an app that has none yet starts from nothing, one whose file is there
// but cannot be read is left alone (else that one setting would replace all of its others).
static bool sdPrefsToEdit(const std::string& path, std::string* out) {
    if (sdReadPrefs(path, out)) return true;
    out->clear();
    for (const std::string& p : {path, path + ".bak"}) {
        struct stat st;
        if (lstat(p.c_str(), &st) == 0 || errno != ENOENT) {
            ALOGW("sdmove: %s cannot be read; its settings are left as they are", p.c_str());
            return false;
        }
    }
    return true;
}

static std::string sdShown(const std::string& path) {   // a path as the user knows it
    const std::string emu = "/storage/emulated/0";
    if (path.compare(0, emu.size(), emu) == 0) return trDyn("Internal storage") + path.substr(emu.size());
    const std::string self = "/storage/self/primary";
    if (path.compare(0, self.size(), self) == 0) return trDyn("Internal storage") + path.substr(self.size());
    if (path.compare(0, 17, "/storage/emulated") == 0 || path.compare(0, 13, "/storage/self") == 0)
        return path;   // another user, or all of them
    if (path.compare(0, 9, "/storage/") == 0) {   // the volume's own folder shows as the card itself
        const size_t rest = path.find('/', 9);
        return trDyn("microSD card") + (rest == std::string::npos ? std::string() : path.substr(rest));
    }
    return path;
}

static bool sdIsDir(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// A file anywhere under path (or path is one), but in its top-level skipDirs. Links are not followed
// below path. Stops at the first.
static bool sdHasFiles(const std::string& path, const std::vector<std::string>& skipDirs, int depth = 0) {
    struct stat st;
    if ((depth == 0 ? stat(path.c_str(), &st) : lstat(path.c_str(), &st)) != 0) return false;
    if (S_ISREG(st.st_mode)) return true;
    if (!S_ISDIR(st.st_mode) || depth > 16) return false;
    DIR* d = opendir(path.c_str());
    if (!d) return false;
    bool any = false;
    while (!any) {
        dirent* e = readdir(d);
        if (!e) break;
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        if (depth == 0 && std::find(skipDirs.begin(), skipDirs.end(), n) != skipDirs.end()) continue;
        any = sdHasFiles(path + "/" + n, skipDirs, depth + 1);
    }
    closedir(d);
    return any;
}

// The bytes of the regular files under path as a move copies them: not the folders skipDirs names
// (relative paths), nor files with an extension of skipExts, or of skipTopExts in path itself. Counting
// stops once past cap.
static uint64_t sdTreeBytes(const std::string& path, const std::vector<std::string>& skipDirs,
                            const std::vector<std::string>& skipExts, const std::vector<std::string>& skipTopExts, uint64_t cap,
                            const std::string& rel = std::string(), int depth = 0) {
    struct stat st;
    if ((depth == 0 ? stat(path.c_str(), &st) : lstat(path.c_str(), &st)) != 0) return 0;
    if (S_ISREG(st.st_mode)) {
        const size_t dot = path.find_last_of('.'), sl = path.find_last_of('/');
        if (dot != std::string::npos && (sl == std::string::npos || dot > sl + 1)) {
            for (const auto& x : skipExts)
                if (strcasecmp(path.c_str() + dot + 1, x.c_str()) == 0) return 0;
            for (const auto& x : skipTopExts)
                if (depth == 1 && strcasecmp(path.c_str() + dot + 1, x.c_str()) == 0) return 0;
        }
        return (uint64_t)st.st_size;
    }
    if (!S_ISDIR(st.st_mode) || depth > 16) return 0;
    if (!rel.empty() && std::find(skipDirs.begin(), skipDirs.end(), rel) != skipDirs.end()) return 0;
    DIR* d = opendir(path.c_str());
    if (!d) return 0;
    uint64_t total = 0;
    while (total <= cap) {
        dirent* e = readdir(d);
        if (!e) break;
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        total += sdTreeBytes(path + "/" + n, skipDirs, skipExts, skipTopExts, cap - total, rel.empty() ? n : rel + "/" + n,
                             depth + 1);
    }
    closedir(d);
    return total;
}

// What a move says: a banner, or in setup (mSdMoveAuto) a line for its page.
void NanoMenu::sdMoveNotice(const std::string& msg) {
    if (msg.empty()) return;
    if (mSdMoveQuiet || mSdMoveQuietJob) { ALOGW("sdmove: %s", msg.c_str()); return; }   // the look after a game says nothing
    if (!mSdMoveAuto || mSdMoveAdopt) { photoShowBanner(msg); return; }
    if (mSdMoveAutoNote.find(msg) != std::string::npos) return;
    mSdMoveAutoNote += (mSdMoveAutoNote.empty() ? "" : "\n") + msg;
}

// A gamelist's <alternativeEmulator>: ES-DE writes it before <gameList> and reads it there or inside.
static tinyxml2::XMLElement* sdGamelistAltEmu(tinyxml2::XMLDocument& doc) {
    if (tinyxml2::XMLElement* e = doc.FirstChildElement("alternativeEmulator")) return e;
    tinyxml2::XMLElement* root = doc.FirstChildElement("gameList");
    return root ? root->FirstChildElement("alternativeEmulator") : nullptr;
}

static void sdGamelistPutAltEmu(tinyxml2::XMLDocument& doc, tinyxml2::XMLNode* ae) {
    tinyxml2::XMLNode* decl = doc.FirstChild() && doc.FirstChild()->ToDeclaration() ? doc.FirstChild() : nullptr;
    if (decl) doc.InsertAfterChild(decl, ae);
    else doc.InsertFirstChild(ae);
}

// The card is the microSD slot's (an MMC disk), not a USB drive.
static bool sdIsSlot(const std::string& storagePath) {
    return nanoplat::get().volumes->isSlot(storagePath);
}

// GAMMAOS (Thimsy): the card's own mount (/mnt/media_rw/<id>) is open to the shipped emulators: vold
// gives a card's files group sdcard_rw (exFAT, FAT, NTFS; mode 0770), and ProcessList gives the
// emulators that group and external_storage (which opens /mnt/media_rw). Nano's links to the card's
// emulator_config then name the card's own mount: a file create through MediaProvider's FUSE waits
// seconds while the card writes (hakuX's hard disk hangs the game), there a few ms. A card that is
// not (ext4, f2fs: files of their own owners; a build before this) keeps links to /storage/<id>.
// SELinux has no rule letting apps into the card's own mount: a device that enforces it (the Cube
// boots permissive) keeps links to /storage/<id> too. And per package: ProcessList gives the groups
// only to the emulators Thimsy ships, signed like the APK it ships (owner decision rr1-16); an app
// without them (a hakuX kept from an earlier build signed with another key) would get EACCES there,
// with no fallback to FUSE, so its links name /storage/<id> (sdLinkTarget, emusync::linkFormFor).
// See sdcard_speed_findings.md. The mount's group, mode and SELinux checks are the platform's
// (nanoplat::Volumes::directMountOk; W37-storage): on Linux /storage/<id> is the card's own mount, with
// no FUSE layer, so the answer there is no.
static bool sdDirectOk(const std::string& id) {
    return emusync::isVolumeId(id) && nanoplat::get().volumes->directMountOk(id);
}

// The card at card (/storage/<id>) by its id and its own serial, in *key. false: its serial was not read
// since it went in, and mayRead is false (the render thread, which never waits for the card).
static bool sdCardKey(const std::string& card, bool mayRead, std::string* key) {
    const std::string id = card.substr(card.find_last_of('/') + 1);
    std::string serial;
    const bool known = nanoplat::get().volumes->serial(id, mayRead, &serial);
    *key = emusync::cardKey(id, serial);
    return known;
}

// Read here (a worker thread) so that sdCardKey knows it on the render thread.
void sdCardSerialRead(const std::string& card) {
    std::string key;
    sdCardKey(card, true, &key);
}

// What system_server says of pkg's card groups (NanoPermGrantBridge's decision, emusync::kCardGroupsProp):
// 1 yes, 0 no, -1 not published yet.
static int sdCardGroups(const std::string& pkg) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get((std::string(emusync::kCardGroupsProp) + pkg).c_str(), v, "");
    return emusync::cardGroupsFrom(v);
}

// What a link of pkg's to a card folder names (path in either form): the card's own mount when
// sdDirectOk and pkg gets the card groups, else /storage/<id>; before the decision is published, a
// link already there (current) keeps its form (emusync::linkFormFor). Any other path as it is.
static std::string sdLinkTarget(const std::string& path, const std::string& pkg, const std::string& current = std::string()) {
    const std::string id = emusync::cardVolume(path);
    return id.empty() ? path : emusync::linkFormFor(path, sdDirectOk(id), sdCardGroups(pkg), current);
}

// The microSD card: the first removable volume Nano can write to, as apps see it (/storage/XXXX-XXXX),
// the slot's before a USB drive's.
std::string NanoMenu::sdCardRoot() {
    return nanoplat::get().volumes->cardRoot();
}

// ---------------------------------------------------------------------------
// Move ES-DE to microSD
// ---------------------------------------------------------------------------

// The systems in ES-DE's ROM folder that Nano has none for (ES-DE lists every system folder holding
// games, and the card's gamelists name them, xbox for one): ES-DE's ROMDirectory when it is a folder,
// else ROMs beside the ES-DE folder.
void NanoMenu::esdeAddCardSystems() {
    if (!esdeStoreReady()) return;
    const std::string roms = esdeRomDirectory();
    if (!roms.empty()) gsAutoAddFromRoot(roms, true);
}

void NanoMenu::esdeMoveOffer() {
    // Over a running or paused game or app: its files would move under it.
    if (property_get_bool("sys.gammaos.nano.app_launched", false)) {
        photoShowBanner(trDyn("Close the game first."));
        return;
    }
    if (esdeStoreMode()) {   // moved before: the card's ES-DE folder read again, its systems added
        esdeGamelistDrain(kEsdeDrainMs);   // Nano's own edits in what is read (else it is read once they are)
        esdeStoreReload(false);
        esdeAddCardSystems();
        photoShowBanner(trDyn("ES-DE is already on the microSD card."));
        return;
    }
    const std::string sd = sdCardRoot();
    if (sd.empty()) { photoShowBanner(trDyn("Insert a microSD card first.")); return; }
    mSdMoveRoot = sd;
    // Short enough for a 640x480 screen's dialog.
    const std::string body = trDyn("Moves the ES-DE folder, gamelists, collections, favourites and game media to the "
                                   "microSD card. The card then holds the only copy. Nothing on it is overwritten.");
    openConfirmDialog(63, "Move ES-DE to microSD", body, "Move");
}

// Nano's data as ES-DE files in the staging folder, then the move. Render thread.
void NanoMenu::esdeMoveStart() {
    if (mScrapeRunning || !mScrapeMoveDst.empty() || mFileJobKind != 0 || !mBgScrapeRun.empty()
        || !nanoscraper::newestWaitingRun().empty()) {
        sdMoveNotice(trDyn("Another copy or scrape is running"));
        return;
    }
    const std::string sd = mSdMoveRoot;
    if (sd.empty() || access(sd.c_str(), W_OK) != 0) { sdMoveNotice(trDyn("Insert a microSD card first.")); return; }
    scraperEnsureLoaded();
    romNameOverrideFor(std::string());   // loads the title overrides
    if (mScrapeIndexLoadErr || mRomNamesLoadErr) {
        sdMoveNotice(trDyn("Nano's game data could not be read. Nothing was moved."));
        return;
    }
    // Nano's gamelist edits written before anything is staged or moved (some only when the card was the
    // store before): the staged copies must have them, and no write may land in a folder being moved.
    if (!esdeGamelistDrain(kEsdeDrainMs)) {
        sdMoveNotice(trDyn("A file operation is running. Try again when it finishes."));
        return;
    }
    // One Nano process at a time (the home, the overlay): the staging folders below are the same for both.
    // esdeSdTick has the lock already when it starts this; a move that starts keeps it (sdMoveFinish).
    struct EsdeLock {
        int fd;
        ~EsdeLock() { if (fd >= 0) close(fd); }
    } esdeLock{-1};
    if (mEsdeSdLockFd < 0) {
        esdeLock.fd = open(kEsdeSdLock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (esdeLock.fd < 0 || flock(esdeLock.fd, LOCK_EX | LOCK_NB) != 0) {
            sdMoveNotice(trDyn("Another copy or scrape is running"));
            return;
        }
    }
    if (esdeStoreMode()) { sdMoveNotice(trDyn("ES-DE is already on the microSD card.")); return; }   // the other one did it
    nanoseam::apps::forceStop("org.es_de.frontend");   // not writing its gamelists while they move
    const std::string card = sd + "/ES-DE";
    const std::string backup = std::string(kBackupRoot) + "/ES-DE";
    const std::string internal = kEsdeInternal;
    sdRemoveTree(kEsdeStage);
    sdRemoveTree(kEsdeStageMerged);
    sdMkdirs(kEsdeStage);
    std::vector<std::string> merged;   // under the internal ES-DE folder: their data is in the staged files
    mSdMoveUnmapped.clear();
    // A file the card has. A copy that an earlier try of this move left when it was cut short is none: it
    // may be torn, or older than what is here, so it is made again from this device's own.
    const auto cutCopy = nanofilejob::cutCopies(sdMoveMark(sd, true));
    auto onCard = [&](const std::string& rel) {
        return access((card + "/" + rel).c_str(), F_OK) == 0 && !cutCopy(card + "/" + rel);
    };
    // ES-DE's ROM folder once the card is the store: games are filed under its folders' names as they
    // will be then (esdeRootFolder), a folder ES-DE has no system for (md) under its own.
    std::string romDir;
    if (onCard("settings/es_settings.xml")) romDir = esdeSettingsGetIn(card + "/settings/es_settings.xml", "ROMDirectory");
    if (romDir.empty()) romDir = esdeSettingsGetIn(internal + "/settings/es_settings.xml", "ROMDirectory");
    if (romDir.empty() || access(romDir.c_str(), F_OK) != 0) {
        romDir = sd + "/ROMs";
        if (access(romDir.c_str(), F_OK) != 0) romDir.clear();
    }
    struct StagingRomDir {
        std::string& m;
        StagingRomDir(std::string& member, const std::string& v) : m(member) { m = v; }
        ~StagingRomDir() { m.clear(); }
    } stagingRomDir(mEsdeStagingRomDir, romDir.empty() ? std::string("/") : romDir);
    mEsdeRootsCache.clear();
    mEsdeRootsLook.reset();
    // A file the card has already is merged with it, entry by entry (the card's entries win), and
    // replaces it (kEsdeStageMerged); another goes beside what is there (kEsdeStage).
    auto stage = [&](const std::string& rel, const std::string& text) {
        return sdWriteFile(std::string(onCard(rel) ? kEsdeStageMerged : kEsdeStage) + "/" + rel, text);
    };
    auto fail = [&](const char* msg) {
        sdMoveNotice(trDyn(msg));
        sdRemoveTree(kEsdeStage);
        sdRemoveTree(kEsdeStageMerged);
    };

    // Gamelists: the card's (if any), the internal one's entries it lacks, then Nano's favourites,
    // hidden games, titles, play times and metadata. Favourites and hidden games are added; a value
    // the card or ES-DE has stays. Nano's emulator picks stay this device's (nano_game_emulators.json,
    // nano_systems.json): no label is written (OA-46, OA-55 Q5).
    struct Game {
        bool fav = false, unfav = false, hidden = false;
        std::string name, played;
        const ScrapeEntry* se = nullptr;
    };
    std::map<std::string, std::map<std::string, Game>> games;   // gamelist (relative to ES-DE/) -> rel -> data
    auto at = [&](const std::string& rom) -> Game* {
        std::string gl, rel;
        if (!esdeRomRef(rom, &gl, &rel, nullptr)) return nullptr;
        return &games[gl.substr(internal.size() + 1)][rel];
    };
    for (const auto& r : mXmbFavorites) {
        if (Game* g = at(r)) g->fav = true; else mSdMoveUnmapped.push_back("favorite\t" + r);
    }
    for (const auto& r : mEsdeUnfavorites) if (Game* g = at(r)) g->unfav = true;
    for (const auto& kv : mHiddenGames) {
        if (Game* g = at(kv.second)) g->hidden = true; else mSdMoveUnmapped.push_back("hidden\t" + kv.second);
    }
    for (const auto& kv : mRomNameOverride) {
        if (Game* g = at(kv.first)) g->name = kv.second; else mSdMoveUnmapped.push_back("title\t" + kv.first + "\t" + kv.second);
    }
    // Only an entry with a title or metadata: one with only art or a "not found" adds nothing to a gamelist.
    for (const auto& kv : mScrapeIndex) {
        const ScrapeEntry& e = kv.second;
        if (e.title.empty() && e.synopsis.empty() && e.rating.empty() && e.releaseDate.empty() &&
            e.developer.empty() && e.publisher.empty() && e.genre.empty() && e.players.empty())
            continue;
        if (Game* g = at(kv.first)) g->se = &e;
    }
    // Recently Played, in its order, as play times (the gamelists' <lastplayed> is what it is read from).
    {
        const time_t now = time(nullptr);
        for (size_t i = 0; i < mXmbRecent.size(); i++) {
            Game* g = at(mXmbRecent[i].romPath);
            if (!g) continue;
            const time_t t = now - (time_t)i * 60;
            struct tm lt;
            localtime_r(&t, &lt);
            char b[32];
            strftime(b, sizeof(b), "%Y%m%dT%H%M%S", &lt);
            g->played = b;
        }
    }
    // The internal gamelists the card has too: merged with it, never one replacing the other.
    if (DIR* d = opendir((internal + "/gamelists").c_str())) {
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            const std::string rel = std::string("gamelists/") + e->d_name + "/gamelist.xml";
            if (onCard(rel) && access((internal + "/" + rel).c_str(), F_OK) == 0) games[rel];
        }
        closedir(d);
    }
    if (!mSdMoveUnmapped.empty()) {   // games in no system folder: kept for the user, not lost
        std::string text;
        for (const auto& l : mSdMoveUnmapped) text += l + "\n";
        if (!sdWriteFile(std::string(kEsdeStage) + "/nano/not-in-a-system-folder.txt", text)) {
            fail("Nano's game data could not be prepared. Nothing was moved.");
            return;
        }
    }
    auto pathOf = [](tinyxml2::XMLElement* g) {
        const tinyxml2::XMLElement* pe = g->FirstChildElement("path");
        std::string p = pe && pe->GetText() ? pe->GetText() : "";
        while (p.compare(0, 2, "./") == 0) p.erase(0, 2);
        return p;
    };
    for (const auto& file : games) {
        const std::string from = internal + "/" + file.first, there = card + "/" + file.first;
        const bool exists = access(from.c_str(), F_OK) == 0;
        bool cardHas = onCard(file.first);
        tinyxml2::XMLDocument doc, other;
        if (cardHas && !sdLoadXmlTwice(doc, there)) {   // not read, so not shown to be damaged: kept
            fail("An ES-DE gamelist could not be read. Nothing was moved.");
            ALOGW("sdmove: %s cannot be opened or read", there.c_str());
            return;
        }
        if (cardHas && (doc.ErrorID() != tinyxml2::XML_SUCCESS || !doc.FirstChildElement("gameList"))) {
            // Damaged (read, but not a gamelist: a write the card lost): set aside beside it, never
            // deleted or written over; the internal one, or a new one, takes its place.
            std::string aside;
            if (!sdadopt::setAside(there, time(nullptr), &aside)) {
                fail("An ES-DE gamelist could not be read. Nothing was moved.");
                ALOGW("sdmove: %s cannot be read", there.c_str());
                return;
            }
            ALOGW("sdmove: %s is damaged; set aside as %s", there.c_str(), aside.c_str());
            doc.Clear();
            cardHas = false;
        }
        if (exists && (cardHas ? other : doc).LoadFile(from.c_str()) != tinyxml2::XML_SUCCESS) {
            fail("An ES-DE gamelist could not be read. Nothing was moved.");
            ALOGW("sdmove: %s cannot be read", from.c_str());
            return;
        }
        tinyxml2::XMLElement* root = doc.FirstChildElement("gameList");
        if (!root) {
            if (exists || cardHas) { fail("An ES-DE gamelist could not be read. Nothing was moved."); return; }
            doc.InsertEndChild(doc.NewDeclaration());
            root = doc.NewElement("gameList");
            doc.InsertEndChild(root);
        }
        // Games by path, and folders ("\x01" + path); the favourites the card's own entries have.
        std::unordered_map<std::string, tinyxml2::XMLElement*> byPath;
        std::unordered_set<std::string> cardFavs;
        auto keyOf = [&](tinyxml2::XMLElement* g) {
            const std::string p = pathOf(g);
            return p.empty() ? p : (strcmp(g->Name(), "folder") == 0 ? "\x01" : "") + p;
        };
        for (tinyxml2::XMLElement* g = root->FirstChildElement(); g; g = g->NextSiblingElement()) {
            if (strcmp(g->Name(), "game") != 0 && strcmp(g->Name(), "folder") != 0) continue;
            const std::string k = keyOf(g);
            if (k.empty()) continue;
            byPath.emplace(k, g);
            const tinyxml2::XMLElement* f = g->FirstChildElement("favorite");
            if (cardHas && f && f->GetText() && !strcmp(f->GetText(), "true")) cardFavs.insert(k);
        }
        // The internal entries the card's gamelist lacks, and the values it lacks of the others.
        if (cardHas && exists) {
            tinyxml2::XMLElement* oroot = other.FirstChildElement("gameList");
            if (!oroot) { fail("An ES-DE gamelist could not be read. Nothing was moved."); return; }
            if (tinyxml2::XMLElement* ae = sdGamelistAltEmu(other))
                if (!sdGamelistAltEmu(doc)) sdGamelistPutAltEmu(doc, ae->DeepClone(&doc));
            for (tinyxml2::XMLElement* g = oroot->FirstChildElement(); g; g = g->NextSiblingElement()) {
                if (strcmp(g->Name(), "game") != 0 && strcmp(g->Name(), "folder") != 0) continue;
                const std::string k = keyOf(g);
                auto it = byPath.find(k);
                if (it == byPath.end()) {
                    tinyxml2::XMLNode* copy = g->DeepClone(&doc);
                    root->InsertEndChild(copy);
                    if (!k.empty()) byPath.emplace(k, copy->ToElement());
                    continue;
                }
                for (tinyxml2::XMLElement* c = g->FirstChildElement(); c; c = c->NextSiblingElement())
                    if (!it->second->FirstChildElement(c->Name())) it->second->InsertEndChild(c->DeepClone(&doc));
            }
            // The internal values the card's differ from: kept in Nano Backup (setup deletes them).
            std::string orig;
            if (!mSdMoveAuto && !(sdReadFile(from, &orig) && sdWriteFile(backup + "/" + file.first, orig))) {
                fail("Nano's game data could not be prepared. Nothing was moved.");
                return;
            }
        }
        for (const auto& kv : file.second) {
            const Game& d = kv.second;
            const ScrapeEntry* se = d.se;
            const bool anything = d.fav || d.unfav || d.hidden || !d.name.empty() || !d.played.empty() || se;
            if (!anything) continue;
            tinyxml2::XMLElement* g;
            auto it = byPath.find(kv.first);
            if (it != byPath.end()) {
                g = it->second;
            } else {
                if (!d.fav && !d.hidden && d.name.empty() && d.played.empty() && !se) continue;
                g = doc.NewElement("game");
                tinyxml2::XMLElement* pe = doc.NewElement("path");
                pe->SetText(("./" + kv.first).c_str());
                g->InsertEndChild(pe);
                root->InsertEndChild(g);
            }
            auto set = [&](const char* k, const std::string& v, bool always) {
                if (v.empty()) return;
                tinyxml2::XMLElement* c = g->FirstChildElement(k);
                if (c && !always) return;
                if (!c) { c = doc.NewElement(k); g->InsertEndChild(c); }
                c->SetText(v.c_str());
            };
            if (d.fav) set("favorite", "true", true);
            else if (d.unfav && !cardFavs.count(kv.first))   // the internal one's favourite the user took back
                if (tinyxml2::XMLElement* c = g->FirstChildElement("favorite")) g->DeleteChild(c);
            if (d.hidden) set("hidden", "true", true);
            set("name", d.name, !cardHas);
            set("lastplayed", d.played, false);
            if (se) {
                set("name", se->title, false);
                set("desc", se->synopsis, false);
                set("rating", esdeGamelistRating(se->rating), false);
                set("releasedate", esdeGamelistDate(se->releaseDate), false);
                set("developer", se->developer, false);
                set("publisher", se->publisher, false);
                set("genre", se->genre, false);
                set("players", se->players, false);
            }
        }
        tinyxml2::XMLPrinter printer;
        doc.Print(&printer);
        if (!stage(file.first, std::string(printer.CStr(), printer.CStrSize() > 0 ? printer.CStrSize() - 1 : 0))) {
            fail("Nano's game data could not be prepared. Nothing was moved.");
            return;
        }
        if (exists) merged.push_back(file.first);
    }

    // Collections: Nano's, joined with an ES-DE collection of the same name on the card and inside.
    std::vector<std::string> collectionNames;
    std::map<std::string, std::vector<std::string>> collections;   // file -> Nano's games
    for (const auto& c : mXmbCollections) {
        const std::string file = esdeCollectionFileName(c.name);
        if (!file.empty()) collections[file] = c.roms;
    }
    if (DIR* d = opendir((internal + "/collections").c_str())) {   // the card has it too: merged
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.size() > 11 && n.compare(0, 7, "custom-") == 0 && n.compare(n.size() - 4, 4, ".cfg") == 0
                && onCard("collections/" + n))
                collections[n.substr(7, n.size() - 11)];
        }
        closedir(d);
    }
    for (const auto& c : collections) {
        const std::string rel = "collections/custom-" + c.first + ".cfg";
        std::vector<std::string> lines;
        auto addLines = [&](const std::string& text) {
            for (size_t p = 0; p < text.size();) {
                size_t nl = text.find('\n', p);
                if (nl == std::string::npos) nl = text.size();
                std::string l = text.substr(p, nl - p);
                while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
                if (!l.empty() && std::find(lines.begin(), lines.end(), l) == lines.end()) lines.push_back(l);
                p = nl + 1;
            }
        };
        std::string old;
        if (onCard(rel)) {
            if (!sdReadFileTwice(card + "/" + rel, &old)) {   // not read (any lines are a list): kept as it is, nothing moved
                ALOGW("sdmove: %s on the card cannot be opened or read", rel.c_str());
                fail("Nano's game data could not be prepared. Nothing was moved.");
                return;
            }
            addLines(old);
        }
        if (sdReadFile(internal + "/" + rel, &old)) {
            merged.push_back(rel);
            addLines(old);
        }
        for (const auto& r : c.second) {
            const std::string line = esdeCollectionLine(r, romDir, card);
            if (std::find(lines.begin(), lines.end(), line) == lines.end()) lines.push_back(line);
        }
        std::string text;
        for (const auto& l : lines) text += l + "\n";
        if (!stage(rel, text)) {
            fail("Nano's game data could not be prepared. Nothing was moved.");
            return;
        }
        if (mXmbCollections.end() != std::find_if(mXmbCollections.begin(), mXmbCollections.end(),
                                                  [&](const XmbCollection& x) { return esdeCollectionFileName(x.name) == c.first; }))
            collectionNames.push_back(c.first);
    }

    // es_settings.xml: the card's, else the internal one with the media in the ES-DE folder (no
    // MediaDirectory elsewhere); the collections enabled, and the ROM folder and Nano's scraper
    // settings where it has none.
    {
        const std::string rel = "settings/es_settings.xml";
        const bool cardHas = onCard(rel);
        std::string text;
        if (cardHas && !sdReadFileTwice(card + "/" + rel, &text)) {   // not read: kept as it is, nothing moved
            ALOGW("sdmove: %s on the card cannot be opened or read", rel.c_str());
            fail("Nano's game data could not be prepared. Nothing was moved.");
            return;
        }
        const std::string staged = std::string(cardHas ? kEsdeStageMerged : kEsdeStage) + "/" + rel;
        const bool have = cardHas || sdReadFile(internal + "/" + rel, &text);
        if (have && !sdWriteFile(staged, text)) {
            fail("Nano's game data could not be prepared. Nothing was moved.");
            return;
        }
        if (have && !cardHas) merged.push_back(rel);   // else the internal copy clashes, to Nano Backup
        if (have && !cardHas && !esdeSettingsGetIn(staged, "MediaDirectory").empty()) esdeSettingsSetIn(staged, "MediaDirectory", "");
        if (!collectionNames.empty()) {
            std::string enabled = esdeSettingsGetIn(staged, "CollectionSystemsCustom");
            for (const auto& n : collectionNames) {
                bool listed = false;
                for (size_t p = 0; p <= enabled.size();) {
                    size_t q = enabled.find(',', p);
                    if (q == std::string::npos) q = enabled.size();
                    if (enabled.compare(p, q - p, n) == 0 && q - p == n.size()) { listed = true; break; }
                    p = q + 1;
                }
                if (!listed) enabled += (enabled.empty() ? "" : ",") + n;
            }
            esdeSettingsSetIn(staged, "CollectionSystemsCustom", enabled);
        }
        if (!romDir.empty() && esdeSettingsGetIn(staged, "ROMDirectory").empty()) esdeSettingsSetIn(staged, "ROMDirectory", romDir);
        for (const auto& kv : esdeSettingsFromProps())
            if (esdeSettingsGetIn(staged, kv.first).empty()) esdeSettingsSetIn(staged, kv.first, kv.second.first, kv.second.second);
    }

    // The media folders: ES-DE's own MediaDirectory and Nano's ES-DE Media Folder, wherever they
    // are, all to downloaded_media on the card (the default one moves with the ES-DE folder).
    std::vector<std::string> mediaDirs;
    std::vector<std::string> skipDirs;   // ... the ones inside the ES-DE folder, out of its own move
    {
        std::vector<std::string> named;
        std::string esdeMedia = esdeSettingsGetIn(internal + "/settings/es_settings.xml", "MediaDirectory");
        if (esdeMedia.compare(0, 1, "~") == 0) esdeMedia = internal + esdeMedia.substr(1);   // ~ is the ES-DE folder on Android
        named.push_back(esdeMedia);
        char media[PROPERTY_VALUE_MAX] = {};
        property_get("persist.gammaos.nano.esde.mediadir", media, "");
        named.push_back(media);
        const std::string ci = sdCanon(internal);
        for (std::string m : named) {
            while (m.size() > 1 && m.back() == '/') m.pop_back();
            if (m.size() < 2 || m[0] != '/' || sdCanon(m) == ci + "/downloaded_media") continue;
            if (m.compare(0, card.size() + 1, card + "/") == 0 || m == card) continue;
            const std::string cm = sdCanon(m);
            // Another app's folder (Android/data/<app>, on internal storage or this card: its files would be
            // moved) is refused as a too broad one is: the setting's word does not make them ES-DE's.
            const std::string shared = ci.substr(0, ci.find_last_of('/'));
            const bool othersFolder = (sdUnder(cm, shared) || sdUnder(cm, sdCanon(sd))) && sdSourceRoot(m, kEsdePkg).empty();
            if (othersFolder || sdTooBroad(m, false)) {   // it would go along; its setting would not
                char msg[600];
                snprintf(msg, sizeof(msg), trDyn("The media folder %s holds more than ES-DE media, so nothing was moved. "
                                                 "Choose a folder of its own for the media first."), sdShown(m).c_str());
                sdRemoveTree(kEsdeStage);
                sdRemoveTree(kEsdeStageMerged);
                if (mSdMoveAuto || mSdMoveQuietJob) { sdMoveNotice(msg); return; }   // setup, or esdeSdTick
                feInfoDialog("Move ES-DE to microSD", msg);
                mPs3DlgKeepOpen = true;   // opened from the confirm dialog's accept
                return;
            }
            bool dup = false;
            for (size_t k = 0; k < mediaDirs.size() && !dup; k++) {
                const std::string ck = sdCanon(mediaDirs[k]);
                if (sdUnder(cm, ck)) dup = true;                                         // in one already listed
                else if (sdUnder(ck, cm)) { mediaDirs.erase(mediaDirs.begin() + k); k--; }   // holds one listed
            }
            if (dup) continue;
            if (sdUnder(ci, cm)) continue;   // holds the ES-DE folder (caught above, kept for safety)
            mediaDirs.push_back(m);
            if (sdUnder(cm, ci) && cm != ci) skipDirs.push_back(cm.substr(ci.size() + 1));
        }
    }

    // Covers and fan art: Nano's (named by a hash of the game's path) to covers/ and fanart/ under
    // the game's ES-DE name, the index pointing at them on the card. ES-DE's own cover of a game
    // (any image type) is the one kept; Nano's then clashes with it.
    std::vector<std::string> artRoots = {internal + "/downloaded_media", card + "/downloaded_media"};
    for (const auto& m : mediaDirs) artRoots.push_back(m);
    std::vector<FileCopyPair> pairs;
    std::unordered_map<std::string, ScrapeEntry> index = mScrapeIndex;
    std::set<std::string> artDst;
    const std::string cache = mScrapeCacheDir + "/";
    for (auto& kv : index) {
        std::vector<std::string> sysDirs, names;
        std::string rel, sys;
        if (!esdeMediaLayout(kv.first, -1, &sysDirs, &names, nullptr) || names.empty() || sysDirs.empty()) continue;
        if (!esdeRomRef(kv.first, nullptr, &rel, &sys)) sys = sysDirs[0];   // as esdeMediaStems writes it
        auto move = [&](std::string& path, const char* sub, const char* ext, int bit) {
            if (path.empty()) return;
            if (path.compare(0, internal.size() + 1, internal + "/") == 0) { path = card + path.substr(internal.size()); return; }
            if (path.compare(0, cache.size(), cache) != 0 || path.find("/../") != std::string::npos) return;
            std::string relDst = "/downloaded_media/" + sys + "/" + sub + "/" + names[0] + ext;
            bool have = false;
            for (const auto& r : artRoots) {
                for (const char* e : {".png", ".jpg", ".jpeg", ".webp"}) {
                    const std::string rel = "/" + sys + "/" + sub + "/" + names[0] + e;
                    if (access((r + rel).c_str(), F_OK) == 0) { relDst = "/downloaded_media" + rel; have = true; break; }
                }
                if (have) break;
            }
            if (have) kv.second.artKept |= bit;   // ES-DE's picture: Nano's own copy clashes and goes to the backup
            if (artDst.insert(relDst).second) {
                FileCopyPair p{path, card + relDst};
                p.srcRoot = sdCanon(mScrapeCacheDir);
                p.move = true;
                p.backup = backup + relDst;
                pairs.push_back(p);
            }
            path = card + relDst;
        };
        move(kv.second.box, "covers", ".png", 1);
        move(kv.second.fan, "fanart", ".jpg", 2);
    }
    // Nano's own files: one the card has already gets the entries it lacks (by game).
    // A damaged card copy does not stop the move: it is set aside, never written over. One that
    // cannot be read at all (not shown to be damaged) stops it, and is kept as it is.
    auto stageItems = [&](const std::string& rel, const std::string& text, const char* key,
                          std::string (*keyOf)(const njson::Value&) = nullptr) {
        if (!onCard(rel)) return stage(rel, text);
        std::string cardText, merged;
        if (!sdReadFileTwice(card + "/" + rel, &cardText)) {
            ALOGW("sdmove: %s on the card cannot be opened or read; it is kept, nothing moved", rel.c_str());
            return false;
        }
        // What the player typed (labels, names) and the card's own gives way to goes to Nano Backup: the
        // internal copy is removed after the move. A scrape index fills again.
        bool gaveWay = false;
        const bool typed = rel != "nano/index.json";
        const sdadopt::Merge m = sdadopt::mergeItems(cardText, text, key, &merged, typed ? &gaveWay : nullptr, keyOf);
        if (m == sdadopt::Merge::Merged) {
            if (gaveWay && !sdWriteFile(backup + "/" + rel + ".internal", text, atomicfile::Sync::Folder)) return false;
            return stage(rel, merged);
        }
        if (m == sdadopt::Merge::CardDamaged) {
            // Damaged: read whole, but empty, cut short or not JSON (a write the card lost when the
            // device went off). It holds nothing Nano can use: set aside beside it, Nano's copy in
            // its place (a scrape index fills again as games are scraped).
            std::string aside;
            if (sdadopt::setAside(card + "/" + rel, time(nullptr), &aside)) {
                ALOGW("sdmove: %s on the card is damaged (%zu bytes); set aside as %s, Nano's in its place",
                      rel.c_str(), cardText.size(), aside.c_str());
                if (sdadopt::itemsReadable(text)) return stage(rel, text);
            } else {
                ALOGW("sdmove: %s on the card is damaged and cannot be set aside; left as it is", rel.c_str());
            }
        } else {
            ALOGW("sdmove: Nano's %s cannot be read back; the card's is kept as it is", rel.c_str());
        }
        // Nano's copy, kept in Nano Backup (the internal one goes with the move).
        return sdWriteFile(backup + "/" + rel + ".internal", text, atomicfile::Sync::Folder);
    };
    bool staged = stageItems("nano/index.json", scrapeIndexText(index), "rom");
    {
        njson::Value root = njson::Value::makeObject();
        root.set("version") = njson::Value::makeNumber(1);
        njson::Value items = njson::Value::makeArray();
        for (const auto& kv : mRomNameOverride) {
            njson::Value o = njson::Value::makeObject();
            o.set("rom") = njson::Value::makeString(kv.first);
            o.set("name") = njson::Value::makeString(kv.second);
            items.arr.push_back(std::move(o));
        }
        root.set("items") = std::move(items);
        staged = stageItems("nano/names.json", njson::serialize(root, true), "rom") && staged;
    }
    // The games' Button Map labels (wiibmap53, NanoButtonLabels.h): merged into the card's by game, as the
    // others. A file that does not read is not moved (and stays: it is not removed below).
    {
        std::string labels;
        // A newer Thimsy's file (version 2) is not merged into the card's version 1 either: it would
        // lose the guard that keeps this Thimsy from writing it (wiibmap53 review).
        if (sdReadFile(bmap::labels::kInternalPath, &labels) && sdadopt::itemsReadable(labels) &&
            bmap::labels::fileMovable(labels))
            staged = stageItems(bmap::labels::kEsdeRel, labels, "game", bmap::labels::itemKey) && staged;
        else if (access(bmap::labels::kInternalPath, F_OK) == 0)
            ALOGW("sdmove: %s does not read or is a newer Thimsy's; left where it is", bmap::labels::kInternalPath);
    }
    if (!staged) {
        fail("Nano's game data could not be prepared. Nothing was moved.");
        return;
    }

    // ES-DE's own folder first (its media wins over a Nano cover of the same game), then a media
    // folder chosen elsewhere, the covers, and the staged files.
    std::vector<FileCopyPair> all;
    {
        FileCopyPair p{internal, card};
        p.move = true;
        p.backup = backup;
        p.merged = merged;
        p.mergedInto = {kEsdeStage, kEsdeStageMerged};
        p.skipDirs = skipDirs;
        all.push_back(p);
    }
    for (const auto& m : mediaDirs) {
        // One on internal storage moves; one elsewhere (another card, a USB drive, a share) is copied.
        FileCopyPair p{m, card + "/downloaded_media"};
        const std::string cm = sdCanon(m), cardVol = sdCanon(sd);
        p.srcRoot = sdSourceRoot(m, kEsdePkg);   // "" (not checked) for one that is only copied
        p.move = sdUnder(cm, "/data/media/0") || sdUnder(cm, cardVol);
        p.backup = backup + "/downloaded_media";
        all.push_back(p);
    }
    for (auto& p : pairs) all.push_back(std::move(p));
    if (access(kEsdeStageMerged, F_OK) == 0) {   // the card's files with the entries they lacked: over them
        // Their originals, put back if the move is cancelled or fails before it is done.
        sdRemoveTree(kEsdeCardOrig);
        std::vector<std::string> files;
        sdListFiles(kEsdeStageMerged, std::string(), &files);
        for (const auto& f : files) {
            std::string text;
            if (!sdReadFile(card + "/" + f, &text) || !sdWriteFile(std::string(kEsdeCardOrig) + "/" + f, text)) {
                sdRemoveTree(kEsdeCardOrig);
                fail("Nano's game data could not be prepared. Nothing was moved.");
                return;
            }
        }
        FileCopyPair p{kEsdeStageMerged, card};
        p.move = true;
        p.overwrite = true;
        p.flush = true;   // whole on the card before it takes the place of the only one
        all.push_back(p);
    }
    {
        FileCopyPair p{kEsdeStage, card};
        p.move = true;
        p.backup = backup;
        p.group = kGroupEsde;   // switching Nano to the card is this move's relocation
        all.push_back(p);
    }
    mFileJobBackupRoot = backup;
    mSdMoveCard = card;
    mSdMoveOldScrapeDir = mScrapeCacheDir;
    mFileJobStopPkgs.clear();
    if (!fileCopyStart(3, "Move ES-DE to microSD", std::move(all))) {
        sdRemoveTree(kEsdeStage);
        sdRemoveTree(kEsdeStageMerged);
        sdRemoveTree(kEsdeCardOrig);
        return;
    }
    if (esdeLock.fd >= 0) std::swap(mEsdeSdLockFd, esdeLock.fd);   // until the move ends
    if (mSdMoveAuto) mScrapeProgActive = false;   // setup draws the progress itself
}

// Setup, Keep ES-DE on the microSD card: the move runs only when the internal ES-DE folder has
// files. Without any, an ES-DE folder already on the card is used as it is; nothing is created.
bool NanoMenu::esdeMoveAuto() {
    if (esdeStoreMode()) return false;
    const std::string sd = sdCardRoot();
    if (sd.empty()) return false;
    if (!sdHasFiles(kEsdeInternal, {})) {
        if (sdIsDir(sd + "/ES-DE")) esdeUseCard(sd + "/ES-DE");
        return false;
    }
    mSdMoveRoot = sd;
    esdeMoveStart();
    return mFileJobKind == 3;
}

// The card's ES-DE folder as Nano's store, as it is, nothing moved (as the move's relocation does).
// Nothing on the card is written over: the card's systems, titles and settings are read from it.
void NanoMenu::esdeUseCard(const std::string& esdeDir) {
    esdeGamelistDrain(kEsdeDrainMs);   // edits for the folder used before written first (else read once they are)
    property_set("persist.gammaos.nano.esde.mediadir", "");
    property_set("persist.gammaos.scraper.dir", (esdeDir + "/nano").c_str());
    property_set("persist.gammaos.nano.esde.dir", esdeDir.c_str());
    property_set(kEsdeSdProp, "-");
    esdeStoreReload(false);
    esdeAddCardSystems();
    sdMoveNotice(trDyn("Thimsy now uses the ES-DE folder on the microSD card."));
    ALOGI("sdmove: ES-DE folder now %s, used as it is", esdeDir.c_str());
}

// Setup's choice of Keep ES-DE on the microSD card (kEsdeSdProp): the card's id, or none ("").
void NanoMenu::esdeSdWant(const std::string& card) {
    property_set(kEsdeSdProp, card.empty() ? "-" : card.substr(card.find_last_of('/') + 1).c_str());
}

// The card's ES-DE folder holds what a move from this device left there when it was cut short: it may be
// half of it, or torn, and is not used as it is while the whole one is on internal storage.
static bool esdeCardCut(const std::string& card) { return nanofilejob::cutShort(sdMoveMark(card, true)); }

// Setup, Keep ES-DE on the microSD card, once its move is done or did not start: a card with an
// ES-DE folder is used even when the move did not go through (a file it could not read, no room),
// with what setup put on internal storage left there. Else (none there, or half of an earlier move of
// this device: esdeCardCut) esdeSdTick tries again at the home.
void NanoMenu::esdeSetupAfterMove() {
    if (!mSetupSdEsde) return;
    const std::string sd = sdCardRoot();
    if (sd.empty()) return;
    if (sdadopt::afterSetupMove(esdeStoreMode(), sdIsDir(sd + "/ES-DE"), esdeCardCut(sd)) == sdadopt::Act::UseAsIs) {
        ALOGW("sdmove: setup: ES-DE was not moved; the card's ES-DE folder is used as it is");
        esdeUseCard(sd + "/ES-DE");
    }
}

// At the home screen (emuSdTick, every few seconds): Keep ES-DE on the microSD card, chosen in setup
// for a card whose ES-DE folder Nano does not use yet (its move failed, or the card was out), is done
// once it can be, whatever happened to the emulator files: the card's folder as it is when there is
// nothing to move, else Move ES-DE to microSD once each time the card comes in (the card's copies
// win, the internal ones that clash stay in Nano Backup; nothing asked). A move that fails still
// leaves Nano on the card's ES-DE folder, as it is, when it has one; one the user cancels is not
// tried again (esdeHomeMoveEnd).
// A device set up before this, with emulator files kept on the card, takes the card's ES-DE folder
// as it is when it is Nano's (it has nano/systems.json): nothing is moved. True when a move started.
bool NanoMenu::esdeSdTick() {
    if (mEsdeSdLockFd >= 0 && mFileJobKind != 3) { close(mEsdeSdLockFd); mEsdeSdLockFd = -1; }
    const int64_t now = elapsedRealtime();
    if (mEsdeSdCheckMs != 0 && now - mEsdeSdCheckMs < 10000) return false;
    mEsdeSdCheckMs = now;
    char want[PROPERTY_VALUE_MAX] = {}, tried[PROPERTY_VALUE_MAX] = {};
    property_get(kEsdeSdProp, want, "");
    if (!strcmp(want, "-")) return false;
    sdadopt::EsdeCard s;
    s.storeMode = esdeStoreMode();
    s.want = want;
    const std::string sd = s.storeMode ? std::string() : sdCardRoot();
    property_get(kEsdeSdTriedProp, tried, "");
    if (!sd.empty()) {
        s.cardId = sd.substr(sd.find_last_of('/') + 1);
        s.slotCard = sd == emuSdSlotCard();
        s.cardHasEsde = sdIsDir(sd + "/ES-DE");
        s.cardHasNanoSystems = access((sd + "/ES-DE/nano/systems.json").c_str(), F_OK) == 0;
        s.emuSd = emuSdMode();
        s.triedThisMount = s.cardId == tried;
        if (!s.want.empty() && s.cardId == s.want) s.internalHasFiles = sdHasFiles(kEsdeInternal, {});
    }
    if (tried[0] && !s.storeMode && s.cardId != tried) property_set(kEsdeSdTriedProp, "");   // that card went
    sdadopt::Act act = sdadopt::esdeDecide(s);
    if (act == sdadopt::Act::UseAsIs) {   // looked at only then
        s.cardCut = esdeCardCut(sd);
        if (s.cardCut) s.internalHasFiles = sdHasFiles(kEsdeInternal, {});
        act = sdadopt::esdeDecide(s);
    }
    switch (act) {
    case sdadopt::Act::None:
        return false;
    case sdadopt::Act::Forget:
        property_set(kEsdeSdProp, "-");
        return false;
    case sdadopt::Act::UseAsIs:
    case sdadopt::Act::Move:
        break;
    }
    // One Nano process does it (both look); not over a dialog, a scrape or another copy.
    bool scraping;
    { std::lock_guard<std::mutex> lk(mScrapeMutex); scraping = mScrapeRunning; }
    // Nor under an open Button Map: a label typed while the move runs would go to the file it removes.
    if (mPs3DlgActive || bmapActive() || scraping || !mScrapeMoveDst.empty() || mFileJobKind != 0 || !mBgScrapeRun.empty()
        || !nanoscraper::newestWaitingRun().empty()) {
        mEsdeSdCheckMs = 0;
        return false;
    }
    if (mEsdeSdLockFd < 0) {
        const int fd = open(kEsdeSdLock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (fd < 0) return false;
        if (flock(fd, LOCK_EX | LOCK_NB) != 0) { close(fd); return false; }
        mEsdeSdLockFd = fd;
    }
    if (esdeStoreMode()) return false;   // the other process did it meanwhile
    if (act == sdadopt::Act::UseAsIs || !sdHasFiles(kEsdeInternal, {})) {
        if (s.want.empty()) ALOGI("sdmove: set up before; the ES-DE folder on %s is Nano's: it is used as it is", sd.c_str());
        if (sdIsDir(sd + "/ES-DE")) esdeUseCard(sd + "/ES-DE");
        return false;
    }
    property_set(kEsdeSdTriedProp, s.cardId.c_str());
    ALOGI("sdmove: Keep ES-DE on the microSD card: moving it to %s", sd.c_str());
    mSdMoveRoot = sd;
    mSdMoveQuietJob = true;   // its notices to the log, its clashes kept in Nano Backup
    mEsdeSdRetry = true;
    esdeMoveStart();
    if (mFileJobKind == 3) return true;
    mSdMoveQuietJob = false;
    mEsdeSdRetry = false;
    esdeHomeMoveEnd(false);
    return false;
}

// The home's move (esdeSdTick) did not start or failed: the card's ES-DE folder as it is while that
// card is in, with what is on internal storage left there (as setup does), else (also when that folder is
// half of an earlier move, esdeCardCut) tried again when the card comes back. Cancelled: nothing
// changes, and it is never tried again (Move ES-DE to microSD in the menu still does it).
void NanoMenu::esdeHomeMoveEnd(bool cancelled) {
    const std::string sd = mSdMoveRoot;
    const bool in = !sd.empty() && sdCardRoot() == sd;
    switch (sdadopt::afterHomeMove(cancelled, in, in && sdIsDir(sd + "/ES-DE"), in && esdeCardCut(sd))) {
    case sdadopt::Act::UseAsIs:
        ALOGW("sdmove: ES-DE was not moved to %s; the card's ES-DE folder is used as it is", sd.c_str());
        esdeUseCard(sd + "/ES-DE");
        break;
    case sdadopt::Act::Forget:
        ALOGW("sdmove: moving ES-DE to %s was cancelled; not tried again", sd.c_str());
        property_set(kEsdeSdProp, "-");
        break;
    default:
        ALOGW("sdmove: ES-DE was not moved to %s; tried again when the card comes back or at the next start", sd.c_str());
        break;
    }
}

// ---------------------------------------------------------------------------
// Move Emulator Files to microSD
// ---------------------------------------------------------------------------

// PPSSPP's memory stick (the folder holding PSP/): memstick_dir.txt in its app folder, else the
// root of internal storage. "" when it is a folder picked through Android (a content:// address).
std::string ppssppMemstick() { return ppssppMemstickAt(std::string()); }

std::string flycastHome(std::string* prefs) { return flycastHomeAt(std::string(), prefs); }   // home_directory

static std::string mupenDataDir(bool* internal) {
    std::string prefs;
    sdReadPrefs(kMupenPrefs, &prefs);
    return mupenDataDirFrom(prefs, internal);
}

// A setting's folder is there (not on a card or drive that is out, say): only then is it moved.
static bool sdExists(const std::string& dir) {
    struct stat st;
    return stat(sdCanon(dir).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// An argument too long for the command property goes in this file (NanoUriGrant.argFile), which
// only root and system can write; the command then names it: "<package>|@<token>".
static std::string sdUriArgFile(const std::string& token) { return "/data/system/nano_uri_grant_" + token + ".txt"; }

// Argument files a Nano that was stopped mid-command left (each is deleted once answered): those
// over a minute old, well past the longest wait for an answer, so not one in use.
static void sdUriArgSweep() {
    DIR* d = opendir("/data/system");
    if (!d) return;
    const time_t now = time(nullptr);
    while (dirent* e = readdir(d)) {
        if (strncmp(e->d_name, "nano_uri_grant_", 15) != 0) continue;
        const std::string p = std::string("/data/system/") + e->d_name;
        struct stat st;
        if (lstat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode) && now - st.st_mtime > 60) unlink(p.c_str());
    }
    closedir(d);
}

static bool sdUriArgWrite(const std::string& path, const std::string& arg) {
    const std::string tmp = path + ".tmp";
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (fd < 0) return false;
    bool ok = write(fd, arg.data(), arg.size()) == (ssize_t)arg.size();
    ok = fchmod(fd, 0644) == 0 && ok;   // system_server reads it
    ok = close(fd) == 0 && ok;
    if (!ok || rename(tmp.c_str(), path.c_str()) != 0) { unlink(tmp.c_str()); return false; }
    return true;
}

// Gives pkg a folder on a volume as if it had been picked through Android, or takes it back (NanoNetBridge).
static bool sdUriCommand(const char* verb, const char* pkg, const std::string& volume, const std::string& rel) {
    static const char kProp[] = "sys.gammaos.nano.uri_grant";
    std::string arg = std::string(pkg) + "|" + volume + "|" + rel;
    if (arg.size() > 4096) {   // NanoUriGrant.ARG_FILE_MAX
        ALOGW("sdmove: folder %s for %s too long to send", verb, pkg);
        return false;
    }
    // One at a time (the hakuX folders and a move to microSD can overlap): there is one command and
    // one answer property.
    static std::mutex mu;
    std::lock_guard<std::mutex> lock(mu);
    // And one at a time across the two Nano processes: an answer names only the package, so the other's
    // would be taken for this one's. Let go when this returns (the wait below has an end).
    struct CommandLock { int fd; ~CommandLock() { if (fd >= 0) close(fd); } } commandLock{
        open("/data/system/nano_uri_grant.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600)};
    if (commandLock.fd >= 0) flock(commandLock.fd, LOCK_EX);
    // "<13-digit sequence>|uri_revoke|" goes ahead of it. Longer (a card with a 36-character volume
    // id, as on the Cube): in a file of its own, named by a token unique to this process and time.
    struct ArgFile { std::string path; ~ArgFile() { if (!path.empty()) unlink(path.c_str()); } } argFile;
    if (arg.size() + 25 >= PROPERTY_VALUE_MAX) {
        sdUriArgSweep();
        const std::string token = std::to_string(uptimeMillis()) + std::to_string(getpid());
        if (!sdUriArgWrite(sdUriArgFile(token), arg)) {
            ALOGW("sdmove: folder %s for %s: could not write its argument file", verb, pkg);
            return false;
        }
        argFile.path = sdUriArgFile(token);
        arg = std::string(pkg) + "|@" + token;
    }
    property_set(kProp, "");
    for (int attempt = 0; attempt < 2; attempt++) {   // a Wi-Fi command sent meanwhile replaces it unread
        if (!nanoNetBridgeCmd(verb, arg)) return false;
        for (int i = 0; i < 50; i++) {
            usleep(100000);
            char v[PROPERTY_VALUE_MAX] = {};
            property_get(kProp, v, "");
            if (std::string(v) == std::string("ok|") + pkg) return true;
            if (std::string(v) == std::string("fail|") + pkg) return false;
        }
    }
    ALOGW("sdmove: no answer to the folder %s for %s", verb, pkg);
    return false;
}

bool sdUriGrant(const char* pkg, const std::string& volume, const std::string& rel) {
    return sdUriCommand("uri_grant", pkg, volume, rel);
}

bool sdUriRevoke(const char* pkg, const std::string& volume, const std::string& rel) {
    return sdUriCommand("uri_revoke", pkg, volume, rel);
}

void NanoMenu::emuMoveOffer() {
    // Over a running or paused game or app: its files would move under it.
    if (property_get_bool("sys.gammaos.nano.app_launched", false)) {
        photoShowBanner(trDyn("Close the game first."));
        return;
    }
    const std::string sd = sdCardRoot();
    if (sd.empty()) { photoShowBanner(trDyn("Insert a microSD card first.")); return; }
    mSdMoveRoot = sd;
    // Short enough for a 640x480 screen's dialog.
    const std::string body = trDyn("Moves emulator settings, saves and states to the microSD card. Vita3K, Azahar and hakuX's "
                                   "hard disk stay on internal storage. Saves kept beside the games stay there. "
                                   "Nothing is overwritten.");
    openConfirmDialog(64, "Move Emulator Files to microSD", body, "Move");
}

static bool sdAppMkdirs(const std::string& appRoot, const std::string& dir, std::string* made);
static bool sdHakuxDiskThere(const std::string& target);
static bool sdVolumeAbsent(const std::string& id);

// ---------------------------------------------------------------------------
// hakuX's hard disk stays on internal storage (hakuxhdd-1..6). Its `native` folder holds the virtual
// Xbox hard disk (hdd), written all the time, and the save states. With the files on the card, the
// folder itself is a real folder on internal storage and only the parts that follow the card are
// links (emusync::internalOnly: states). An earlier build made the whole folder a link to the card:
// that one is replaced by a real folder holding a copy of the hard disk (the card's copy stays,
// never deleted by Nano) and a link for each part that follows the card.
// ---------------------------------------------------------------------------
static const char kHakuxFiles[] = "/data/data/com.rfandango.haku_x/files";
static const char kHakuxSplit[] = "/data/data/com.rfandango.haku_x/files/native.split";

// <folder>.<name>-new: where a child is copied to before it takes its place.
static std::string hakuxCopyName(const std::string& name) { return std::string(kHakuxNative) + "." + name + "-new"; }

static std::string hakuxLinkTarget() {
    char buf[PATH_MAX];
    const ssize_t n = readlink(kHakuxNative, buf, sizeof buf - 1);
    if (n <= 0) return std::string();
    buf[n] = 0;
    return buf;
}

// A swap that stopped between taking the link away and putting the new folder in its place: the new
// folder (complete, it was built beside) takes the place.
static void hakuxRecover() {
    struct stat st;
    if (lstat(kHakuxNative, &st) != 0 && lstat(kHakuxSplit, &st) == 0 && S_ISDIR(st.st_mode)
        && rename(kHakuxSplit, kHakuxNative) == 0)
        ALOGW("sdmove: hakuX's folder was left half changed; finished");
}

// An earlier build's move that stopped part way left native.nanomove (the folder as it was, on
// internal storage). No `native` at all: it is put back as the folder. A real `native` beside it: each
// internal-only child (the hard disk) that the folder lacks is moved back in from it. Nothing is
// deleted or copied over; what is left in it stays for the owner. What needs its label: *relabel.
static void hakuxRestoreLeftover(const emusync::InternalOnly& t, std::vector<std::string>* relabel) {
    const std::string aside = std::string(kHakuxNative) + ".nanomove";
    struct stat st;
    if (lstat(aside.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return;
    if (lstat(kHakuxNative, &st) != 0) {
        if (rename(aside.c_str(), kHakuxNative) == 0) {
            ALOGW("sdmove: hakuX's folder left by an earlier move was put back");
            relabel->push_back(kHakuxNative);
        }
        return;
    }
    if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) return;   // a link: the plan finishes that move first
    std::vector<std::string> kids;
    if (DIR* d = opendir(aside.c_str())) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n != "." && n != ".." && emusync::staysInternal(t, n)) kids.push_back(n);
        }
        closedir(d);
    }
    for (const auto& n : kids) {
        const std::string into = std::string(kHakuxNative) + "/" + n;
        if (lstat(into.c_str(), &st) == 0) continue;   // hakuX made its own: the old one stays where it is
        if (rename((aside + "/" + n).c_str(), into.c_str()) == 0) {
            ALOGW("sdmove: hakuX's %s left by an earlier move was put back", n.c_str());
            relabel->push_back(into);
        }
    }
}

// The folder p itself and what is directly in it have the label `want` (len bytes). Not the whole tree:
// this is asked at every look, and hakuX's C: holds thousands of files.
static bool hakuxLabelled(const std::string& p, const char* want, ssize_t len) {
    const auto same = [want, len](const std::string& f) {
        char have[256] = {};
        const ssize_t n = lgetxattr(f.c_str(), "security.selinux", have, sizeof have - 1);
        return n == len && memcmp(want, have, (size_t)len) == 0;
    };
    if (!same(p)) return false;
    bool ok = true;
    if (DIR* d = opendir(p.c_str())) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n == "." || n == "..") continue;
            if (!same(p + "/" + n)) { ok = false; break; }
        }
        closedir(d);
    }
    return ok;
}

// A real `native` whose internal-only folder (hdd) is not labelled as `native` is: a stop between
// hakuxFinish's rename and its restorecon left it so, or an earlier build, whose restorecon labelled
// the folder and nothing in it. hakuX could not open its disk where SELinux enforces. Added to *relabel.
static void hakuxRelabel(const emusync::InternalOnly& t, std::vector<std::string>* relabel) {
    struct stat st;
    char want[256] = {};
    if (lstat(kHakuxNative, &st) != 0 || !S_ISDIR(st.st_mode)) return;
    const ssize_t wn = lgetxattr(kHakuxNative, "security.selinux", want, sizeof want - 1);
    if (wn <= 0) return;
    std::vector<std::string> kids;
    if (DIR* d = opendir(kHakuxNative)) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n != "." && n != ".." && emusync::staysInternal(t, n)) kids.push_back(n);
        }
        closedir(d);
    }
    for (const auto& n : kids) {
        const std::string p = std::string(kHakuxNative) + "/" + n;
        if (lstat(p.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        if (hakuxLabelled(p, want, wn) || std::find(relabel->begin(), relabel->end(), p) != relabel->end()) continue;
        ALOGW("sdmove: hakuX's %s was not labelled as its folder; labelled now", n.c_str());
        relabel->push_back(p);
    }
}

// Labels the trees on a thread of its own: a hard disk holds thousands of files and emuMoveStart runs on
// the render thread (Nano's 8 s watchdog). Only labels change, so nothing waits for it. While an earlier
// one still runs nothing is started; the next look finds what is left (hakuxRelabel).
static void hakuxRelabelAside(std::vector<std::string> paths) {
    static std::atomic<bool> sBusy{false};
    if (paths.empty() || sBusy.exchange(true)) return;
    std::thread([paths = std::move(paths)]() {
        nanoThreadNormalPriority();
        for (const auto& p : paths) sdRelabel(p, true, 120000);
        sBusy = false;
    }).detach();
}

// Both folders hold the same names, and every file the same size (the copy engine checked each
// file's bytes as it wrote it; this catches a whole file or folder missing). What the engine never
// copies for a copy that keeps its source is left out on both sides: an interrupted copy's
// <name>.nanocopy, and links, FIFOs and sockets inside (else a card folder holding one never
// matches its copy, and the copy is made again at every look).
static bool sdTreeSame(const std::string& a, const std::string& b) {
    struct stat sa, sb;
    if (lstat(a.c_str(), &sa) != 0 || lstat(b.c_str(), &sb) != 0) return false;
    if (S_ISDIR(sa.st_mode) != S_ISDIR(sb.st_mode)) return false;
    if (!S_ISDIR(sa.st_mode)) return S_ISLNK(sa.st_mode) || sa.st_size == sb.st_size;
    std::set<std::string> na, nb;
    for (int side = 0; side < 2; side++) {
        const std::string& dir = side == 0 ? a : b;
        DIR* d = opendir(dir.c_str());
        if (!d) return false;
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n == "." || n == "..") continue;
            struct stat st;
            if (lstat((dir + "/" + n).c_str(), &st) == 0
                && (S_ISREG(st.st_mode) ? nanofilejob::isTempName(e->d_name) : !S_ISDIR(st.st_mode)))
                continue;
            (side == 0 ? na : nb).insert(n);
        }
        closedir(d);
    }
    if (na != nb) return false;
    for (const auto& n : na) if (!sdTreeSame(a + "/" + n, b + "/" + n)) return false;
    return true;
}

// name in the folder dfd and everything under it given to uid:gid, walked by descriptor: a folder is
// opened (never through a link) and changed through what was opened, anything else changed as itself
// (a link, not what it points at). The folders are the app's: by path, it could put a link in the
// place of one between the look and the change, and root would give the link's target to the app.
static void sdChownAt(int dfd, const char* name, uid_t uid, gid_t gid) {
    const int fd = openat(dfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        if (fchownat(dfd, name, uid, gid, AT_SYMLINK_NOFOLLOW) != 0) ALOGW("sdmove: chown %s failed", name);
        return;
    }
    if (fchown(fd, uid, gid) != 0) ALOGW("sdmove: chown %s failed", name);
    DIR* d = fdopendir(fd);
    if (!d) { close(fd); return; }
    std::vector<std::string> names;
    while (dirent* e = readdir(d))
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) names.push_back(e->d_name);
    for (const auto& n : names) sdChownAt(fd, n.c_str(), uid, gid);
    closedir(d);
}

// path and everything under it given to uid:gid (links themselves, never what they point at). A
// link anywhere in the path to it changes nothing.
static void sdChownTree(const std::string& path, uid_t uid, gid_t gid) {
    const size_t sl = path.find_last_of('/');
    const int pfd = sl == std::string::npos ? -1 : nanofilejob::openNoFollow(sl == 0 ? "/" : path.substr(0, sl), O_PATH | O_DIRECTORY);
    if (pfd < 0) { ALOGW("sdmove: chown %s failed: its folder cannot be opened", path.c_str()); return; }
    sdChownAt(pfd, path.c_str() + sl + 1, uid, gid);
    close(pfd);
}

// The old whole-folder link (to linkTarget, a folder on the card) replaced by a real folder: each of
// names (the internal-only children) taken from its copy <folder>.<name>-new on internal storage, and
// a link to the card's folder of each child that follows the card. Built beside the link
// (native.split) and put in its place with two renames, so a stop in between is finished by
// hakuxRecover. The card's folder is never changed (but for an empty one made for a link). false:
// the link is as it was.
static bool hakuxSwap(const std::string& linkTarget, const std::vector<std::string>& names,
                      const emusync::InternalOnly& t) {
    struct stat ls, ps, st;
    if (lstat(kHakuxNative, &ls) != 0 || !S_ISLNK(ls.st_mode) || lstat(kHakuxFiles, &ps) != 0 || linkTarget.empty()
        || stat(kHakuxNative, &st) != 0 || !S_ISDIR(st.st_mode))
        return false;
    // Only the link Nano's move made: one hakuX (or the user) pointed elsewhere is not split by root.
    static const char kCardNative[] = "/emulator_config/hakux/native";   // right under the card's own folder
    const std::string linkAs = emusync::storageForm(linkTarget);
    const size_t tail = sizeof kCardNative - 1;
    if (emusync::cardVolume(linkTarget).empty() || linkAs.size() < tail || linkAs.compare(linkAs.size() - tail, tail, kCardNative) != 0
        || std::count(linkAs.begin(), linkAs.end(), '/') != 5) {
        ALOGW("sdmove: hakuX's folder links to %s, not to the card's folder; left as it is", linkTarget.c_str());
        return false;
    }
    for (const auto& n : names) {
        if (!sdTreeSame(linkTarget + "/" + n, hakuxCopyName(n))) {
            ALOGW("sdmove: hakuX's %s: the copy on internal storage is not the card's; the link stays", n.c_str());
            return false;
        }
    }
    // Every child of the card's folder gets a place: the internal-only ones are the copies made beside
    // (a missing copy stops the swap), all the others (states, and anything hakuX or an earlier build
    // put there) stay reachable as a link to the card. A folder that cannot be read changes nothing.
    std::vector<std::string> cardKids;
    if (DIR* d = opendir(linkTarget.c_str())) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n != "." && n != "..") cardKids.push_back(n);
        }
        closedir(d);
    } else {
        ALOGW("sdmove: hakuX's card folder cannot be read; the link stays");
        return false;
    }
    std::vector<std::string> links;
    for (const auto& n : cardKids) {
        // Only folders are copied (the plan's copyNames): a file with an internal-only name (hdd-*,
        // .restore*) stays reachable as a link, like the others, rather than keeping the link for good.
        struct stat ks;
        if (!emusync::staysInternal(t, n)
            || (lstat((linkTarget + "/" + n).c_str(), &ks) == 0 && !S_ISDIR(ks.st_mode))) {
            links.push_back(n);
            continue;
        }
        if (std::find(names.begin(), names.end(), n) == names.end()) {
            ALOGW("sdmove: hakuX's %s on the card has no copy yet; the link stays", n.c_str());
            return false;
        }
    }
    for (const auto& l : t.linked)
        if (std::find(links.begin(), links.end(), l) == links.end()) links.push_back(l);
    // Every step in hakuX's files folder is by descriptor from that folder, opened never through a
    // link: the folder is the app's, and a link it put in the place of native.split (or of files)
    // meanwhile must not take root's renames, links and chowns somewhere else.
    struct FdEnd { int fd; ~FdEnd() { if (fd >= 0) close(fd); } };
    static const char kSplitName[] = "native.split", kNativeName[] = "native";
    auto copyName = [](const std::string& n) { return std::string("native.") + n + "-new"; };   // hakuxCopyName's, in files
    const FdEnd files{nanofilejob::openNoFollow(kHakuxFiles, O_PATH | O_DIRECTORY)};
    if (files.fd < 0) return false;
    nanofilejob::treeRemoveAt(files.fd, kSplitName);   // an earlier try's
    if (mkdirat(files.fd, kSplitName, 0771) != 0) return false;
    const FdEnd split{openat(files.fd, kSplitName, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
    bool ok = split.fd >= 0 && fchown(split.fd, ps.st_uid, ps.st_gid) == 0;
    for (const auto& n : names) {
        if (!ok) break;
        sdChownTree(hakuxCopyName(n), ps.st_uid, ps.st_gid);
        ok = renameat(files.fd, copyName(n).c_str(), split.fd, n.c_str()) == 0;
    }
    for (const auto& l : links) {
        if (!ok) break;
        struct stat lst;
        if (lstat((linkTarget + "/" + l).c_str(), &lst) != 0) sdMkdirs(linkTarget + "/" + l);   // a link to nothing would break the app's first start
        ok = symlinkat((linkTarget + "/" + l).c_str(), split.fd, l.c_str()) == 0
             && fchownat(split.fd, l.c_str(), ps.st_uid, ps.st_gid, AT_SYMLINK_NOFOLLOW) == 0;
    }
    if (ok) sdRelabel(kHakuxSplit, true, 120000);
    // One step: the new folder and the link trade places (renameat2 RENAME_EXCHANGE), so there is no
    // moment without a `native`; the link, now at native.split, is then taken away.
    if (ok && syscall(SYS_renameat2, files.fd, kSplitName, files.fd, kNativeName, 2 /* RENAME_EXCHANGE */) == 0) {
        unlinkat(files.fd, kSplitName, 0);
        ALOGI("sdmove: hakuX's hard disk is on internal storage; the copy on the card (%s) is not deleted", linkTarget.c_str());
        return true;
    }
    // Where the exchange is not offered: the old two steps (hakuxRecover finishes a stop between them).
    if (!ok || unlinkat(files.fd, kNativeName, 0) != 0) {
        ALOGW("sdmove: hakuX's folder could not be split: %s", strerror(errno));
        // What was built goes back to where it was copied (the copies stay for the next try).
        if (split.fd >= 0) {
            for (const auto& n : names) renameat(split.fd, n.c_str(), files.fd, copyName(n).c_str());
            for (const auto& l : links) unlinkat(split.fd, l.c_str(), 0);
        }
        unlinkat(files.fd, kSplitName, AT_REMOVEDIR);
        return false;
    }
    if (renameat(files.fd, kSplitName, files.fd, kNativeName) != 0) {
        ALOGW("sdmove: hakuX's new folder could not take its place: %s", strerror(errno));
        if (symlinkat(linkTarget.c_str(), files.fd, kNativeName) == 0)
            fchownat(files.fd, kNativeName, ls.st_uid, ls.st_gid, AT_SYMLINK_NOFOLLOW);
        else hakuxRecover();   // not even the link: the new folder is put there now
        sdRelabel(kHakuxNative, false, 15000);
        return lstat(kHakuxNative, &st) == 0 && S_ISDIR(st.st_mode);
    }
    ALOGI("sdmove: hakuX's hard disk is on internal storage; the copy on the card (%s) is not deleted", linkTarget.c_str());
    return true;
}

// After the copy (a clean job: fileJobRelocate) or at once when there is nothing to copy: the copies
// <folder>.<name>-new take their place. A link: the swap above. A real folder (a card of another
// device, or hakuX not started yet): each copy becomes the folder's child that is not there.
static bool hakuxFinish() {
    const emusync::InternalOnly* t = emusync::internalOnlyFor(kHakuxPkg);
    if (!t) return true;
    std::vector<std::string> copies;
    struct stat st;
    // Every <folder>.<name>-new beside the folder whose name stays internal (hdd, and any hdd-* or
    // .restore* the card held).
    if (DIR* d = opendir(kHakuxFiles)) {
        const std::string pre = "native.", suf = "-new";
        while (dirent* e = readdir(d)) {
            const std::string f = e->d_name;
            if (f.size() <= pre.size() + suf.size() || f.compare(0, pre.size(), pre) != 0
                || f.compare(f.size() - suf.size(), suf.size(), suf) != 0)
                continue;
            const std::string n = f.substr(pre.size(), f.size() - pre.size() - suf.size());
            if (emusync::staysInternal(*t, n) && lstat(hakuxCopyName(n).c_str(), &st) == 0 && S_ISDIR(st.st_mode))
                copies.push_back(n);
        }
        closedir(d);
    }
    if (copies.empty()) return true;
    if (lstat(kHakuxNative, &st) == 0 && S_ISLNK(st.st_mode)) return hakuxSwap(hakuxLinkTarget(), copies, *t);
    struct stat ps;
    if (lstat(kHakuxFiles, &ps) != 0 || lstat(kHakuxNative, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    // By descriptor from files and native, opened never through a link (both are the app's: a link
    // put in place of native meanwhile must not take the copy somewhere else).
    struct FdEnd { int fd; ~FdEnd() { if (fd >= 0) close(fd); } };
    const FdEnd files{nanofilejob::openNoFollow(kHakuxFiles, O_PATH | O_DIRECTORY)};
    const FdEnd native{files.fd < 0 ? -1 : openat(files.fd, "native", O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
    if (native.fd < 0) return false;
    bool ok = true;
    for (const auto& n : copies) {
        const std::string into = std::string(kHakuxNative) + "/" + n;
        if (fstatat(native.fd, n.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0) continue;   // hakuX made its own meanwhile: kept; the copy is not used
        sdChownTree(hakuxCopyName(n), ps.st_uid, ps.st_gid);
        if (renameat(files.fd, ("native." + n + "-new").c_str(), native.fd, n.c_str()) != 0) { ok = false; continue; }
        sdRelabel(into, true, 120000);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Azahar and Vita3K keep their whole user folder on internal storage (emusync::internalOnly, whole:
// internalonly-1..). The move to the card no longer moves or re-points it. A folder an earlier build
// moved to <card>/emulator_config (the emulator's settings name it there) is copied back: each part
// to <name>.nano-new beside its place (the copy engine checks every file's bytes and the room on
// internal storage), compared with the card's, renamed into place, and only then is the emulator
// pointed at it. The card's copy is never deleted.
// ---------------------------------------------------------------------------
static const char kBackCopy[] = ".nano-new";
// Where Azahar's folders come back to on internal storage (its own spelling of a folder picked through Android).
static const char kAzaharBackBase[] = "/storage/emulated/0/azahar";

// What is at path: nothing, an empty folder, or something (a file, a folder with files, or what cannot be looked at).
static emusync::Spot sdSpot(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return emusync::Spot::Absent;
    if (!S_ISDIR(st.st_mode)) return emusync::Spot::Holds;
    DIR* d = opendir(path.c_str());
    if (!d) return emusync::Spot::Holds;   // not looked at: never replaced
    bool any = false;
    while (dirent* e = readdir(d)) {
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) { any = true; break; }
    }
    closedir(d);
    return any ? emusync::Spot::Holds : emusync::Spot::Empty;
}

// Azahar's folder dir (a real path) as a place for its folders to come back to: Holds when one of its
// own (azaharMoveParts: nand, sdmc, ...) is already in it; a folder with only games in it is fine
// (Empty here: nothing of Azahar's own is there).
static emusync::Spot sdAzaharSpot(const std::string& dir) {
    const emusync::Spot self = sdSpot(dir);
    if (self != emusync::Spot::Holds) return self;
    for (const auto& part : azaharMoveParts(std::string(), dir))   // no folder to read: just the names
        if (sdSpot(part.second) == emusync::Spot::Holds) return emusync::Spot::Holds;
    return emusync::Spot::Empty;
}

// The copy dest + ".nano-new" (made by a return) can take dest's place: it is the card's folder (from)
// byte for byte, and dest is not there, or an empty folder. No copy there: true (nothing to do, or an
// earlier try already did it).
static bool sdCopyReady(const std::string& from, const std::string& dest) {
    const std::string copy = dest + kBackCopy;
    struct stat st;
    if (lstat(copy.c_str(), &st) != 0) {
        if (errno == ENOENT && (sdSpot(dest) == emusync::Spot::Holds || !sdHasFiles(from, {}))) return true;
        ALOGW("sdmove: %s has files but there is no copy of it on internal storage; the emulator stays on the card", from.c_str());
        return false;
    }
    if (!sdTreeSame(from, copy)) {
        ALOGW("sdmove: the copy of %s on internal storage is not the card's; the emulator stays on the card", from.c_str());
        return false;
    }
    if (lstat(dest.c_str(), &st) == 0 && (!S_ISDIR(st.st_mode) || sdSpot(dest) == emusync::Spot::Holds)) {
        ALOGW("sdmove: %s is not empty; the copy of the card's folder is not put there", dest.c_str());
        return false;
    }
    return true;
}

// The copy put in dest's place (never replaces what is at dest, but an empty folder). verified: the
// caller has already run sdCopyReady (a big tree is compared once).
static bool sdPutCopyInPlace(const std::string& from, const std::string& dest, uid_t uid, gid_t gid, bool verified = false) {
    const std::string copy = dest + kBackCopy;
    struct stat st;
    if (!verified && !sdCopyReady(from, dest)) return false;
    if (lstat(copy.c_str(), &st) != 0) return true;
    if (lstat(dest.c_str(), &st) == 0 && rmdir(dest.c_str()) != 0) {
        ALOGW("sdmove: %s is not empty; the copy of the card's folder is not put there", dest.c_str());
        return false;
    }
    sdChownTree(copy, uid, gid);
    if (rename(copy.c_str(), dest.c_str()) != 0) {
        ALOGW("sdmove: %s could not be put in place: %s", copy.c_str(), strerror(errno));
        return false;
    }
    sdRelabel(dest, true, 120000);
    return true;
}

// Internal storage is also the system's own: a bring-back keeps at least this much of it free (1 GB,
// or 5% of the partition when that is more). The copy engine refuses a copy that would go below it.
static uint64_t sdInternalSpare() {
    struct statvfs sv;
    uint64_t spare = 1024ull * 1024 * 1024;
    if (statvfs("/data/media/0", &sv) == 0) spare = std::max<uint64_t>(spare, (uint64_t)sv.f_blocks * sv.f_frsize / 20);
    return spare;
}

// Vita3K is pointed at its folder on internal storage.
static bool sdVita3kPointAt(const std::string& folder) {
    std::string cfg;
    if (!nanobios::appFileRead(kVita3kConfig, &cfg)) return false;
    ALOGI("sdmove: Vita3K is on internal storage (%s); anything on the card is not deleted", folder.c_str());
    return sdWriteAppFile(kVita3kConfig, vita3kSetPrefPath(cfg, folder));
}

// Azahar is given its folder on internal storage (/storage/emulated/0/...), made when it is not
// there, as if picked through Android (the same grant as before). The grant can wait many seconds:
// never on the render thread.
static bool sdAzaharGrantAt(const std::string& folder) {
    const std::string prefix = "/storage/emulated/0/";
    if (folder.compare(0, prefix.size(), prefix) != 0) return false;
    const std::string dest = nanora::raRawPath(folder);
    struct stat st, ps;
    if (lstat(dest.c_str(), &st) != 0) {
        sdMkdirs(dest);
        if (lstat(dest.substr(0, dest.find_last_of('/')).c_str(), &ps) == 0) lchown(dest.c_str(), ps.st_uid, ps.st_gid);
        sdRelabel(dest, false, 15000);
    }
    return sdUriGrant(kAzaharPkg, "primary", folder.substr(prefix.size()));
}

// Azahar's settings name that folder (given to it first: sdAzaharGrantAt).
static bool sdAzaharSetDir(const std::string& folder) {
    const std::string prefix = "/storage/emulated/0/";
    if (folder.compare(0, prefix.size(), prefix) != 0) return false;
    const std::string rel = folder.substr(prefix.size());
    std::string prefs;
    if (!sdPrefsToEdit(kAzaharPrefs, &prefs)) return false;
    sdPrefsRemove(&prefs, "LIME3DS_DIRECTORY");   // a different one asks to update the folder
    ALOGI("sdmove: Azahar is on internal storage (%s); anything on the card is not deleted", folder.c_str());
    return sdPrefsSet(&prefs, "CITRA_DIRECTORY", azaharTreeUri("primary", rel)) && sdWriteAppFile(kAzaharPrefs, prefs);
}

// Azahar pointed at its folder on internal storage: given it, then set.
static bool sdAzaharPointAt(const std::string& folder) { return sdAzaharGrantAt(folder) && sdAzaharSetDir(folder); }

// Azahar pointed at internal storage with nothing to copy (planWhole pointOnly) failed on its thread
// (emuMoveStart): the home says so (emuSdTick), as the move would have.
static std::atomic<bool> sAzaharPointFailed{false};
// Azahar is being pointed at internal storage on its own thread (emuMoveStart's point only): an overlay
// launch of Azahar waits for it, so Azahar never starts under the settings write and saves its old
// folder back over it (review51; the move's own job does not list Azahar then).
static std::atomic<bool> sAzaharPointing{false};

// The groups whose files a move brings back to internal storage (their text says so): Vita3K and
// Azahar, and hakuX when the move copies its hard disk from the card into its folder (hakuxBack: a
// pair of its group with relocate, hakuxhdd-2/5). hakuX's other pairs (the links of what follows the
// card) go to the card; a problem is the group's, and the disk is what can be big.
static bool sdReturnGroup(int group, bool hakuxBack = false) {
    return group == kGroupVita3k || group == kGroupAzahar || (hakuxBack && group == kGroupHakux);
}

void NanoMenu::emuMoveStart() {
    mEmuMoveBusy = false;
    mEmuMoveRefused = false;
    if (mScrapeRunning || !mScrapeMoveDst.empty() || mFileJobKind != 0 || mEmuSyncRunning.load() > 0) {
        mEmuMoveBusy = true;
        if (mSdMoveAdopt || !mEmuSdAdoptingId.empty()) return;   // an adoption tries again
        sdMoveNotice(trDyn("Another copy or scrape is running"));
        return;
    }
    const std::string sd = mSdMoveRoot;
    if (sd.empty() || access(sd.c_str(), W_OK) != 0) {
        mEmuMoveRefused = true;
        sdMoveNotice(trDyn("Insert a microSD card first."));
        return;
    }
    // Not while a settings sync (this Nano's or the other's) reads or writes the same settings, or the
    // other Nano's move runs. Taken before the planning below, which already changes things (it removes
    // an earlier try's .nano-new and native.<n>-new copies, points Vita3K and Azahar, makes and swaps
    // hakuX's folder) that a move in the other Nano may be copying into; kept by a move that starts
    // (mEmuMoveLockFd), else let go on return.
    struct MoveLock {
        int fd;
        ~MoveLock() { if (fd >= 0) close(fd); }
    } moveLock{open(kEmuMoveLock, O_RDWR | O_CREAT | O_CLOEXEC, 0600)};
    if (moveLock.fd < 0 || flock(moveLock.fd, LOCK_EX | LOCK_NB) != 0) {
        mFileJobStopPkgs.clear();
        mSdMoveRaIncluded = false;
        mEmuMoveBusy = true;
        if (!mSdMoveAdopt && mEmuSdAdoptingId.empty()) sdMoveNotice(trDyn("Another copy or scrape is running"));
        return;
    }
    const std::string card = sd + "/emulator_config";
    const std::string backup = std::string(kBackupRoot) + "/emulator_config";
    std::vector<FileCopyPair> pairs;
    mFileJobStopPkgs.clear();
    mSdMoveEmuDirs.clear();
    mFileJobFrom.clear();
    mFileJobTo.clear();
    mSdMoveRaIncluded = false;
    mSdMoveLeftOnCard.clear();
    // A folder already on this card (any spelling, or picked through Android) is never copied: its
    // emulator keeps using it there. Copied into emulator_config it would take whatever else the
    // folder holds (Azahar's user folder may be the card's 3DS games folder). One in emulator_config
    // was moved before.
    auto onThisCard = [&](int group, const std::string& from) {
        const SdPlace place = sdCardPlace(from, sd);
        if (place == kSdLeftOnCard) {
            ALOGI("sdmove: %s is on the microSD card already; left there", from.c_str());
            if (std::find(mSdMoveLeftOnCard.begin(), mSdMoveLeftOnCard.end(), group) == mSdMoveLeftOnCard.end())
                mSdMoveLeftOnCard.push_back(group);
        }
        return place != kSdElsewhere;
    };

    char cur[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.retroarch.dir", cur, "");
    if (packageInstalled("com.retroarch.aarch64") && cur[0] == '/' && std::string(cur) != card + "/retroarch"
        && onThisCard(kGroupRetroArch, cur)) {
        // Elsewhere on the card: RetroArch keeps it there.
    } else if (packageInstalled("com.retroarch.aarch64") && std::string(cur) != card + "/retroarch") {
        retroarchMovePairs(card + "/retroarch", backup + "/retroarch", kGroupRetroArch, &pairs);
        mFileJobStopPkgs.push_back("com.retroarch.aarch64");
        mSdMoveRaIncluded = true;
    } else if (packageInstalled("com.retroarch.aarch64") && !mSdMoveAdopt) {
        // Moved before. A RetroArch session that could not read its config ran on its internal
        // defaults and made files there again: they join the card's (its copy of a file wins), and
        // the relocation points both configs at the card again. Nothing made: only the configs.
        if (sdHasFiles(nanora::kRaDefSd, {"thumbnails"})) {
            mFileJobFrom.clear();
            mFileJobTo = card + "/retroarch";
            FileCopyPair p{nanora::kRaDefSd, mFileJobTo};
            p.move = true; p.backup = backup + "/retroarch"; p.group = kGroupRetroArch; p.skipDirs = {"thumbnails"};
            pairs.push_back(p);
            mFileJobStopPkgs.push_back("com.retroarch.aarch64");
            mSdMoveRaIncluded = true;
        } else {
            retroarchHealStart(true);
        }
    }

    if (packageInstalled(kPpssppPkg)) {
        const std::string memstick = ppssppMemstick();
        const std::string to = card + "/ppsspp";
        if (!memstick.empty() && memstick != to
            && (sdExists(memstick) || memstick == "/storage/emulated/0/Android/data/org.ppsspp.ppsspp/files")
            && !onThisCard(kGroupPpsspp, memstick)) {
            // The memory stick holds PSP/ (and PPSSPP's PAUTH/, EXDATA/), or is itself a folder named PSP.
            // Named PSP, PPSSPP keeps PAUTH/ and EXDATA/ inside it; they go beside PSP/ on the card.
            const size_t sl = memstick.find_last_of('/');
            const bool isPsp = strcasecmp(memstick.c_str() + (sl == std::string::npos ? 0 : sl + 1), "PSP") == 0;
            const std::string pspDir = isPsp ? memstick : memstick + "/PSP";
            for (const char* part : {"PSP", "PAUTH", "EXDATA"}) {
                const bool psp = !strcmp(part, "PSP");
                FileCopyPair p{rawStoragePath(psp ? pspDir : (isPsp ? pspDir : memstick) + "/" + part), to + "/" + part};
                p.move = true; p.backup = backup + "/ppsspp/" + part; p.group = kGroupPpsspp;
                if (psp && isPsp) p.skipDirs = {"PAUTH", "EXDATA"};
                if (psp) p.skipExts = sdGameExts("ppsspp");   // PSP/GAME may hold games too
                pairs.push_back(p);
            }
            mSdMoveEmuDirs["ppsspp"] = to;
            mFileJobStopPkgs.push_back(kPpssppPkg);
        }
    }

    if (packageInstalled(kFlycastPkg)) {
        std::string prefs;
        const std::string home = flycastHome(&prefs);
        const std::string to = card + "/flycast";
        if (!home.empty() && home != to && (home == kFlycastDefHome || sdExists(home)) && !onThisCard(kGroupFlycast, home)) {
            const bool own = home == kFlycastDefHome;
            for (const char* part : own ? std::vector<const char*>{""}
                                        : std::vector<const char*>{"emu.cfg", "data", "mappings", "textures"}) {
                FileCopyPair p{rawStoragePath(*part ? home + "/" + part : home), *part ? to + "/" + part : to};
                p.move = true; p.backup = backup + "/flycast" + (*part ? std::string("/") + part : ""); p.group = kGroupFlycast;
                pairs.push_back(p);
            }
            mSdMoveEmuDirs["flycast"] = to;
            mSdMoveEmuDirs["flycast-from"] = home;
            mSdMoveEmuDirs["flycast-own"] = own ? "1" : "";
            mFileJobStopPkgs.push_back(kFlycastPkg);
        }
    }

    if (packageInstalled(kMupenPkg)) {   // M64Plus FZ's game data (saves and states)
        bool internal = false;
        const std::string dir = mupenDataDir(&internal);
        const std::string to = card + "/m64plus";
        if ((internal || (!dir.empty() && (dir == "/storage/emulated/0/M64Plus" || sdExists(dir)))) && dir != to
            && (internal || !onThisCard(kGroupMupen, dir))) {
            FileCopyPair p{internal ? std::string(kMupenInternalData) : rawStoragePath(dir + "/GameData"), to + "/GameData"};
            p.move = true; p.backup = backup + "/m64plus/GameData"; p.group = kGroupMupen;
            pairs.push_back(p);
            mSdMoveEmuDirs["m64plus"] = to;
            mFileJobStopPkgs.push_back(kMupenPkg);
        }
    }

    if (packageInstalled(kArmsx2Pkg)) {   // its data folder, but for the BIOS (set by its own path) and caches
        std::string prefs;
        if (sdReadPrefs(kArmsx2Prefs, &prefs)) {
            bool chosen = false;
            std::string from = armsx2SystemDirFrom(prefs, &chosen);
            const std::string to = card + "/armsx2";
            // No folder chosen (after a reinstall or Clear data): ARMSX2 starts in its own folder on the
            // card when one is in, which is where its newest data is. That folder is the source then, not
            // the internal default (which holds only the BIOS and logs).
            if (!chosen) {
                const std::string cardOwn = sd + "/Android/data/" + kArmsx2Pkg + "/files";
                if (sdExists(cardOwn) && sdHasFiles(cardOwn, {"bios", "cache", "logs"})) from = cardOwn;
            }
            // Its own folder on the card (Android/data/com.armsx2/files, where ARMSX2 puts its data when it
            // starts with no folder chosen and a card is in) is not a place for settings: Android deletes
            // it with the app. Unlike the other folders on the card it is not left there (armsx2cfg-1).
            const bool twin = from[0] == '/' && sdIsAppPrivateFolder(from, sd, kArmsx2Pkg);
            if (from[0] == '/' && from != to && (!chosen || sdExists(from)) && (twin || !onThisCard(kGroupArmsx2, from))) {
                FileCopyPair p{rawStoragePath(from), to};
                p.backup = backup + "/armsx2"; p.group = kGroupArmsx2;
                p.skipExts = sdGameExts("armsx2");
                p.skipTopExts = sdTopGameExts("armsx2");   // its folder may be the PS2 games' own
                if (twin) {
                    // Merged into the card's copy, the newest file of each winning, the one it replaces kept
                    // in Nano Backup; ARMSX2 is pointed at the card's copy and nothing here is deleted.
                    p.replaceOlder = p.saveReplaced = p.relocate = true;
                    p.skipDirs = {"bios", "cache", "logs"};
                    ALOGI("sdmove: ARMSX2's folder %s on the card is merged into %s (newest files win; it is kept)",
                          from.c_str(), to.c_str());
                } else {
                    p.move = true;
                    p.skipDirs = {"bios", "cache", "resources", "logs"};
                }
                pairs.push_back(p);
                mSdMoveEmuDirs["armsx2"] = to;
                mSdMoveEmuDirs["armsx2-from"] = from;
                if (twin) mSdMoveEmuDirs["armsx2-twin"] = "1";
                mFileJobStopPkgs.push_back(kArmsx2Pkg);
            }
        }
    }

    if (packageInstalled(kScummvmPkg)) {   // its saves (its settings file has a fixed place)
        std::string ini;
        if (nanobios::appFileRead(kScummvmIni, &ini)) {
            const std::string from = scummvmSavePath(ini);
            const std::string to = card + "/scummvm/saves";
            if (!from.empty() && from != to && (from == kScummvmDefSaves || sdExists(from)) && !onThisCard(kGroupScummvm, from)) {
                FileCopyPair p{rawStoragePath(from), to};
                p.move = true; p.backup = backup + "/scummvm/saves"; p.group = kGroupScummvm;
                pairs.push_back(p);
                mSdMoveEmuDirs["scummvm"] = to;
                mSdMoveEmuDirs["scummvm-from"] = from;
                mFileJobStopPkgs.push_back(kScummvmPkg);
            }
        }
    }

    // Vita3K and Azahar: their whole user folder stays on internal storage (emusync::internalOnly,
    // whole), so nothing of theirs is moved to the card, and their settings do not point there. One an
    // earlier build moved to <card>/emulator_config (their settings name it there) is copied back to
    // internal storage (sdPutCopyInPlace, then the group's relocate step points the emulator at it);
    // the card's copy stays. A folder the user picked on the card (Azahar's Roms folder) stays too.
    // Their small settings files still follow the card (emusync::items).
    auto wholeAt = [&](const std::string& from) {
        if (from.empty() || from[0] != '/') return emusync::DataAt::Unset;
        const SdPlace place = sdCardPlace(from, sd);
        return place == kSdMovedBefore ? emusync::DataAt::MovedToCard
               : place == kSdLeftOnCard ? emusync::DataAt::OwnCardFolder : emusync::DataAt::Internal;
    };
    // An emulator whose folder (Vita3K's, Azahar's, hakuX's old whole-folder link) is on a card that is
    // not in, or cannot be read on this one: nothing changes (planWhole cardOut, hakuxhdd-3), but it is
    // said, as the menu's move and setup say what they leave. No folder is pointed elsewhere for it.
    bool saidCardOut = false;
    auto sayCardOut = [&](int group, const std::string& dir) {
        if (dir.empty()) return;
        const std::string vol = emusync::cardVolume(dir);
        char msg[600];
        if (!vol.empty() && sdVolumeAbsent(vol))
            snprintf(msg, sizeof(msg), trDyn("%s's files are on a microSD card that is not in (%s). Insert that card to use them."),
                     groupName(group), sdShown(dir).c_str());
        else
            snprintf(msg, sizeof(msg), trDyn("%s's folder on the microSD card (%s) cannot be read. It is left as it is."),
                     groupName(group), sdShown(dir).c_str());
        sdMoveNotice(msg);
        saidCardOut = true;
    };
    // A folder that names another card, not this one (wholeAt: Internal), on a card that is not in.
    auto onAbsentCard = [&](const std::string& dir) {
        const std::string vol = emusync::cardVolume(dir);
        return !dir.empty() && dir[0] == '/' && !vol.empty() && sdVolumeAbsent(vol);
    };
    // The groups whose copy goes to <folder>-from-microsd because their own folder on internal storage
    // holds files (a card of another device, Use the Card's): the emulator then leaves that folder,
    // which the look after a game never does without a word (offered instead, as a big copy is).
    std::set<int> sdAskFirst;
    if (packageInstalled(kVita3kPkg) && emusync::wholeInternalFor(kVita3kPkg)) {
        std::string cfg;
        if (nanobios::appFileRead(kVita3kConfig, &cfg)) {
            const std::string from = vita3kPrefPath(cfg);
            emusync::WholeState ws;
            ws.at = wholeAt(from);
            if (ws.at == emusync::DataAt::OwnCardFolder) onThisCard(kGroupVita3k, from);   // logged, said once
            if (ws.at == emusync::DataAt::MovedToCard) {
                ws.cardThere = sdExists(from);
                ws.hasFiles = ws.cardThere && sdSpot(rawStoragePath(from)) == emusync::Spot::Holds;
            }
            const emusync::WholePlan wp = emusync::planWhole(ws);
            if (wp.cardOut) ALOGW("sdmove: Vita3K's folder is on the microSD card (%s) and cannot be read; left as it is", from.c_str());
            if (wp.cardOut || (ws.at == emusync::DataAt::Internal && onAbsentCard(from))) sayCardOut(kGroupVita3k, from);
            if (wp.copyBack) {
                bool usable = false;
                const std::string base = kVita3kDefPref;
                const std::string target = emusync::wholeReturnFolder(
                    base, sdSpot(rawStoragePath(base)), sdSpot(rawStoragePath(base + emusync::kReturnSuffix)), &usable);
                if (!usable) {
                    ALOGW("sdmove: Vita3K's folder on the card is not copied back: %s and %s%s are not empty", base.c_str(),
                          base.c_str(), emusync::kReturnSuffix);
                    sdMoveNotice(trDyn("Vita3K's files on the microSD card were not copied back: its folder on internal storage is not empty. They stay on the card."));
                } else {
                    const std::string copy = rawStoragePath(target) + kBackCopy;
                    FileCopyPair p{rawStoragePath(from), copy};
                    p.removeFirst = {copy};   // an earlier try's: copied again whole (removed on the job's thread)
                    p.relocate = true;   // the card's copy stays; the emulator is pointed at the copy once all is there
                    p.spare = sdInternalSpare();
                    p.group = kGroupVita3k;
                    pairs.push_back(p);
                    mSdMoveEmuDirs["vita3k"] = target;
                    mSdMoveEmuDirs["vita3k-from"] = rawStoragePath(from);
                    mFileJobStopPkgs.push_back(kVita3kPkg);
                    if (target != base) sdAskFirst.insert(kGroupVita3k);
                }
            }
            if (wp.pointOnly && (!mSdMoveQuiet || !sdPkgRunning(kVita3kPkg))) {
                // Its folder on the card holds nothing: no copy, but Vita3K must not keep filling the card.
                sdStopIfRunning(kVita3kPkg);
                if (!sdVita3kPointAt(kVita3kDefPref))
                    sdMoveNotice(trDyn("Vita3K's folder could not be set to internal storage. It stays on the microSD card."));
            }
        }
    }

    if (packageInstalled(kAzaharPkg) && emusync::wholeInternalFor(kAzaharPkg)) {
        std::string prefs, uri;
        sdReadPrefs(kAzaharPrefs, &prefs);
        const std::string from = azaharDir(prefs, &uri);
        emusync::WholeState ws;
        ws.at = wholeAt(from);
        if (ws.at == emusync::DataAt::OwnCardFolder) onThisCard(kGroupAzahar, from);   // logged, said once
        std::vector<std::pair<std::string, std::string>> have;   // the card's parts (azaharMoveParts) that exist
        if (ws.at == emusync::DataAt::MovedToCard) {
            ws.cardThere = sdExists(from);
            if (ws.cardThere)
                for (const auto& part : azaharMoveParts(rawStoragePath(from), std::string("/x")))
                    if (sdSpot(part.first) != emusync::Spot::Absent) have.push_back(part);
            ws.hasFiles = !have.empty();
        }
        const emusync::WholePlan wp = emusync::planWhole(ws);
        if (wp.cardOut) ALOGW("sdmove: Azahar's folder is on the microSD card (%s) and cannot be read; left as it is", from.c_str());
        if (wp.cardOut || (ws.at == emusync::DataAt::Internal && onAbsentCard(from))) sayCardOut(kGroupAzahar, from);
        if (wp.copyBack) {
            bool usable = false;
            const std::string base = std::string(kAzaharBackBase);
            const std::string target = emusync::wholeReturnFolder(
                base, sdAzaharSpot(rawStoragePath(base)), sdAzaharSpot(rawStoragePath(base + emusync::kReturnSuffix)), &usable);
            if (!usable) {
                ALOGW("sdmove: Azahar's folders on the card are not copied back: %s and %s%s hold Azahar's folders already",
                      base.c_str(), base.c_str(), emusync::kReturnSuffix);
                sdMoveNotice(trDyn("Azahar's files on the microSD card were not copied back: its folder on internal storage already has Azahar's folders. They stay on the card."));
            } else {
                for (const auto& part : have) {   // part.first: on the card; the name is the part's own
                    const std::string name = part.second.substr(part.second.find_last_of('/') + 1);
                    const std::string copy = rawStoragePath(target) + "/" + name + kBackCopy;
                    FileCopyPair p{part.first, copy};
                    p.removeFirst = {copy};   // an earlier try's: copied again whole (removed on the job's thread)
                    p.relocate = true;
                    p.spare = sdInternalSpare();
                    p.group = kGroupAzahar;
                    pairs.push_back(p);
                }
                mSdMoveEmuDirs["azahar"] = target;
                mSdMoveEmuDirs["azahar-from"] = rawStoragePath(from);
                mFileJobStopPkgs.push_back(kAzaharPkg);
                if (target != base) sdAskFirst.insert(kGroupAzahar);
            }
        }
        if (wp.pointOnly && (!mSdMoveQuiet || !sdPkgRunning(kAzaharPkg))) {
            // None of Azahar's own folders are on the card: no copy, but it must not keep filling the card.
            // Its folder grant waits up to 10 s for another grant (the hakuX folders, a ROM folder) and
            // then up to 10 s for system_server's answer: on a thread of its own, never the render
            // thread (Nano's 8 s watchdog). It holds the move lock (a copy of this one's) so no sync
            // writes Azahar's settings meanwhile. A failure is said by the home (emuSdTick), or only
            // logged after a game, as sdMoveNotice does.
            sdStopIfRunning(kAzaharPkg);
            const int lockFd = fcntl(moveLock.fd, F_DUPFD_CLOEXEC, 0);
            const bool quiet = mSdMoveQuiet;
            sAzaharPointing = true;
            std::thread([lockFd, quiet]() {
                nanoThreadNormalPriority();
                if (!sdAzaharPointAt(kAzaharBackBase)) {
                    ALOGW("sdmove: Azahar's folder could not be set to internal storage; it stays on the microSD card");
                    if (!quiet) sAzaharPointFailed = true;
                }
                sAzaharPointing = false;
                if (lockFd >= 0) close(lockFd);
            }).detach();
        }
    }

    if (packageInstalled(kSeedlessPkg)) {   // its saves and states; kept beside the games (its default), they stay there
        std::string prefs, uri;
        sdReadPrefs(kSeedlessPrefs, &prefs);
        int location = kSeedlessSaveBesideGames;
        const std::string from = seedlessSaveDir(prefs, &location, &uri);
        const std::string volume = sd.substr(sd.find_last_of('/') + 1);
        const std::string to = card + "/seedlessds";
        bool any = false;
        if (location == kSeedlessSaveApp) {   // both into one: in a picked folder it keeps them side by side
            for (const char* part : {"backup", "savestates"}) {
                FileCopyPair p{from + "/" + part, to};
                p.move = true; p.backup = backup + "/seedlessds"; p.group = kGroupSeedless;
                pairs.push_back(p);
            }
            any = true;
        } else if (location == kSeedlessSaveFolder && !from.empty() && sdExists(from)
                   && uri != azaharTreeUri(volume, "emulator_config/seedlessds") && !onThisCard(kGroupSeedless, from)) {
            FileCopyPair p{rawStoragePath(from), to};
            p.move = true; p.backup = backup + "/seedlessds"; p.group = kGroupSeedless;
            pairs.push_back(p);
            any = true;
        }
        if (any) {
            mSdMoveEmuDirs["seedlessds"] = to;
            mFileJobStopPkgs.push_back(kSeedlessPkg);
        }
    }

    // No setting for these folders: each is moved, and a link to the card takes its place (linkTo).
    // Android/data is the storage's own folder to apps here (no FUSE in between), so they follow it.
    // The link names the card's own mount when the emulator can write there (sdLinkTarget: the card
    // allows it and the app has the card groups); the copy goes to the same folder by /storage.
    // A folder an earlier move set aside but did not empty (<folder>.nanomove: stopped part way) goes to
    // the card too, after the folder itself, so the newer files win and its clashes go to the backup.
    auto addLinked = [&](const std::string& from, const std::string& to, const std::string& bak, int group) {
        struct stat ls;
        // Never through a link the app put above it: the folder moved would be another one.
        const std::string appFiles = group == kGroupDolphin ? kDolphinUserDir : kHakuxFiles;
        const std::string appRoot = appFiles.substr(0, appFiles.find_last_of('/'));
        if (!sdNoLinkUnder(appRoot, from)) {
            ALOGW("sdmove: %s is reached through a link; left as it is", from.c_str());
            return false;
        }
        bool any = false;
        const bool there = lstat(from.c_str(), &ls) == 0;
        if (!there || S_ISDIR(ls.st_mode)) {   // a folder, or none yet (the link makes it); a link: moved before
            FileCopyPair p{from, to};
            p.move = true; p.backup = bak; p.group = group; p.linkTo = sdLinkTarget(to, groupPkg(group));
            pairs.push_back(p);
            any = true;
        }
        const size_t sl = from.find_last_of('/');
        const std::string parent = from.substr(0, sl), aside = from.substr(sl + 1) + ".nanomove";
        std::vector<std::string> left;   // <folder>.nanomove, and .nanomove.<n> of a move after one that stopped
        if (DIR* d = opendir(parent.c_str())) {
            while (dirent* e = readdir(d)) {
                const std::string n = e->d_name;
                if ((n == aside || n.compare(0, aside.size() + 1, aside + ".") == 0)
                    && lstat((parent + "/" + n).c_str(), &ls) == 0 && S_ISDIR(ls.st_mode))
                    left.push_back(parent + "/" + n);
            }
            closedir(d);
        }
        std::sort(left.begin(), left.end());
        for (const auto& l : left) {
            FileCopyPair p{l, to};
            p.move = true; p.backup = bak; p.group = group;
            pairs.push_back(p);
            any = true;
        }
        return any;
    };
    struct stat st;
    if (packageInstalled(kDolphinPkg) && stat(kDolphinUserDir, &st) == 0 && S_ISDIR(st.st_mode)) {
        bool any = false;
        for (const char* part : {"Config", "GameSettings", "StateSaves", "GC", "Wii", "Load", "ResourcePacks", "ScreenShots", "GBA"})
            any = addLinked(std::string(kDolphinUserDir) + "/" + part, card + "/dolphin/" + part,
                            backup + "/dolphin/" + part, kGroupDolphin) || any;
        if (any) mFileJobStopPkgs.push_back(kDolphinPkg);
    }
    // hakuX: its hard disk (native/hdd) stays on internal storage; only what follows the card is
    // linked (emusync::internalOnly, hakuxhdd-1). hakuX never started (a reinstall, no `files` folder
    // yet): with a hard disk on the card, `native` links to the card's folder until the disk is copied
    // in (below); with none, files/native is made, as the app's, so the links to the card are there
    // before it first starts.
    if (packageInstalled(kHakuxPkg)) {
        const emusync::InternalOnly* split = emusync::internalOnlyFor(kHakuxPkg);
        const std::string cardNative = card + "/hakux/native";
        hakuxRecover();
        if (split) {
            std::vector<std::string> relabel;
            hakuxRestoreLeftover(*split, &relabel);
            hakuxRelabel(*split, &relabel);
            hakuxRelabelAside(std::move(relabel));
        }
        // hakuX never started (no `native` yet) and the card holds a hard disk: `native` is first made
        // the old whole-folder link to the card's folder (as test 50 made it), so the copy below is the
        // migration (hakuxhdd-2: the disk copied in, then the link swapped for a real folder). A copy
        // that is left out (no room, a read error, the card pulled) then leaves hakuX on the card's disk,
        // as the move's summary says, not on a blank disk of its own that the card's would never replace.
        if (split && mSdMoveAuto && !mSdMoveQuiet && lstat(kHakuxNative, &st) != 0 && errno == ENOENT
            && access((std::string(kHakuxNative) + ".nanomove").c_str(), F_OK) != 0 && sdHakuxDiskThere(cardNative)) {
            std::string made;
            struct stat fs;
            const std::string target = sdLinkTarget(cardNative, kHakuxPkg);
            if (sdAppMkdirs("/data/data/com.rfandango.haku_x", kHakuxFiles, &made) && lstat(kHakuxFiles, &fs) == 0
                && symlink(target.c_str(), kHakuxNative) == 0) {
                if (lchown(kHakuxNative, fs.st_uid, fs.st_gid) != 0) ALOGW("sdmove: chown %s failed", kHakuxNative);
                sdRelabel(kHakuxNative, false, 15000);
                ALOGI("sdmove: hakuX never started: its folder links to the card's (%s) until the hard disk is copied in",
                      target.c_str());
            }
            if (!made.empty()) sdRelabel(made, true, 60000);
        }
        emusync::SplitState ss;
        const bool nat = lstat(kHakuxNative, &st) == 0;
        ss.folderLink = nat && S_ISLNK(st.st_mode);
        ss.folderDir = nat && S_ISDIR(st.st_mode);
        ss.parentThere = lstat("/data/data/com.rfandango.haku_x", &st) == 0 && S_ISDIR(st.st_mode);   // sdAppMkdirs makes files and native in it
        ss.mayMake = mSdMoveAuto && !mSdMoveQuiet;
        ss.leftover = access((std::string(kHakuxNative) + ".nanomove").c_str(), F_OK) == 0;
        // Where the card keeps its copy: through the old link, or its own folder.
        std::string cardFrom = cardNative;
        if (ss.folderLink) {
            cardFrom = hakuxLinkTarget();
            ss.linkTargetThere = !cardFrom.empty() && stat(kHakuxNative, &st) == 0 && S_ISDIR(st.st_mode);
        }
        // The internal-only children the card has and internal storage lacks (a copy from an earlier
        // build, or another device's card).
        std::vector<std::string> copyNames;
        if (split && !cardFrom.empty() && (!ss.folderLink || ss.linkTargetThere)) {
            // Every child of the card's folder that stays internal (hdd, and any hdd-* or .restore*).
            // A folder that cannot be read, or a child that cannot be looked at (not just "is not
            // there"), counts as the card being out: nothing is replaced.
            std::vector<std::string> kids;
            if (DIR* d = opendir(cardFrom.c_str())) {
                while (dirent* e = readdir(d)) {
                    const std::string n = e->d_name;
                    if (n != "." && n != ".." && emusync::staysInternal(*split, n)) kids.push_back(n);
                }
                closedir(d);
            } else if (ss.folderLink || errno != ENOENT) {
                ss.linkTargetThere = false;
            }
            for (const auto& n : kids) {
                if (lstat((cardFrom + "/" + n).c_str(), &st) != 0) { ss.linkTargetThere = false; break; }
                if (!S_ISDIR(st.st_mode)) continue;
                if (!ss.folderLink && lstat((std::string(kHakuxNative) + "/" + n).c_str(), &st) == 0) continue;
                copyNames.push_back(n);
            }
            if (!ss.linkTargetThere && ss.folderLink) copyNames.clear();
            ss.wantCopy = !copyNames.empty();
        }
        const emusync::SplitPlan sp = emusync::planSplit(ss);
        if (ss.folderLink && !ss.leftover && !ss.linkTargetThere) {
            ALOGW("sdmove: hakuX's folder links to %s, which cannot be read; left as it is", cardFrom.c_str());
            sayCardOut(kGroupHakux, cardFrom);
        }
        bool any = false;
        if (sp.leftoverFirst) {   // an earlier move's files reach the card first (the link stays)
            any = addLinked(kHakuxNative, cardNative, backup + "/hakux/native", kGroupHakux);
        } else if (split) {
            // A folder that could not be made leaves everything as it is: the copy and the links would
            // make the app's folders as root.
            bool folderOk = true;
            if (sp.makeFolder) {
                std::string made;
                folderOk = sdAppMkdirs("/data/data/com.rfandango.haku_x", kHakuxNative, &made);
                if (folderOk && !made.empty()) sdRelabel(made, true, 60000);
                if (!folderOk) ALOGW("sdmove: hakuX's folder %s could not be made; left as it is", kHakuxNative);
            }
            if (folderOk && sp.copyFromCard) {
                for (const auto& n : copyNames) {
                    FileCopyPair p{cardFrom + "/" + n, hakuxCopyName(n)};
                    // An earlier try's copy is copied again whole (hakuX may have written the card's disk
                    // since, and its partition files keep their sizes, so a copy cannot be checked as
                    // the same); one a stop left built into native.split beside the link goes too, so it
                    // takes no room the new copy needs. Removed on the job's thread, not this one.
                    p.removeFirst = {hakuxCopyName(n)};
                    if (ss.folderLink && n == copyNames.front()) p.removeFirst.push_back(kHakuxSplit);
                    p.relocate = true;   // the card's copy stays; the folder is pointed at the copy when all is there
                    p.spare = sdInternalSpare();   // internal storage: the system's room is kept, as for Vita3K and Azahar
                    p.group = kGroupHakux;
                    pairs.push_back(p);
                    any = true;
                    mSdMoveEmuDirs["hakux-back"] = kHakuxNative;   // its problems are worded as a bring-back (emuMoveSummary)
                }
            } else if (sp.swapLink) {   // nothing of the disk on the card: a real folder at once
                if (!mSdMoveQuiet || !sdPkgRunning(kHakuxPkg)) {
                    sdStopIfRunning(kHakuxPkg);
                    hakuxSwap(cardFrom, {}, *split);
                }
            }
            if (folderOk && sp.linkRest) {
                for (const auto& l : split->linked)
                    any = addLinked(std::string(kHakuxNative) + "/" + l, cardNative + "/" + l,
                                    backup + "/hakux/native/" + l, kGroupHakux) || any;
            }
        }
        if (any) mFileJobStopPkgs.push_back(kHakuxPkg);
    }

    if (mSdMoveQuiet) {
        // The look after a game: only an emulator that made files on internal storage since (one
        // that ran for the first time); the others were pointed at the card when it was adopted.
        char failedProp[PROPERTY_VALUE_MAX] = {};
        property_get(kEmuSdFailedProp, failedProp, "");
        const std::string failed = std::string(",") + failedProp + ",";
        std::set<int> keep;
        for (const auto& p : pairs)   // not one that failed to move this boot (tried again from the menu)
            if (p.group >= 0 && sdHasFiles(p.src, p.skipDirs)
                && failed.find("," + std::to_string(p.group) + ",") == std::string::npos)
                keep.insert(p.group);
        // Not a big move without a word (test 43: 726 MB of hakuX's files took 51 s, and launches were
        // refused all that time with nothing on screen). The groups past nanomovegate's cap are
        // offered once this boot instead (Game Settings > Move Emulator Files to microSD); the
        // others move. Each folder is logged, to see why one is a folder again.
        char offeredProp[PROPERTY_VALUE_MAX] = {};
        property_get(kEmuSdOfferedProp, offeredProp, "");
        std::string offeredList = offeredProp;
        auto wasOffered = [&](int g) {
            return ("," + offeredList + ",").find("," + std::to_string(g) + ",") != std::string::npos;
        };
        const uint64_t cap = nanomovegate::kQuietMoveMaxBytes;
        std::vector<std::pair<int, uint64_t>> groupBytes;   // in the move's order
        for (const auto& p : pairs) {
            if (!keep.count(p.group)) continue;
            if (wasOffered(p.group)) { keep.erase(p.group); continue; }
            struct stat ls;
            const bool there = lstat(p.src.c_str(), &ls) == 0;
            // A bring-back into the -from-microsd folder (the emulator's own folder holds files) is
            // never done without a word: it is offered like a big one, and the menu's move says so.
            const uint64_t b = sdAskFirst.count(p.group) ? cap + 1 : sdTreeBytes(p.src, p.skipDirs, p.skipExts, p.skipTopExts, cap);
            ALOGI("sdmove: after a game: group %d: %s is %s, %s%llu bytes", p.group, p.src.c_str(),
                  !there ? "not there" : S_ISLNK(ls.st_mode) ? "a link" : S_ISDIR(ls.st_mode) ? "a folder" : "a file",
                  b > cap ? "over " : "", (unsigned long long)std::min(b, cap));
            auto it = std::find_if(groupBytes.begin(), groupBytes.end(),
                                   [&](const std::pair<int, uint64_t>& gb) { return gb.first == p.group; });
            if (it == groupBytes.end()) groupBytes.emplace_back(p.group, b);
            else it->second = std::min(cap + 1, it->second + b);
        }
        std::vector<int> offered;
        nanomovegate::quietGroupsKept(groupBytes, cap, &offered);
        if (!offered.empty()) {
            // New files are offered for moving to the card; Vita3K's and Azahar's own folders, and
            // hakuX's hard disk (its pairs that copy into its folder), are still there from an earlier
            // build and are offered for coming back (their words). Each pair is counted where it goes,
            // so hakuX's disk is not called new files for the card; a pair with nothing in it names none.
            uint64_t bytes[2] = {0, 0};
            std::string names[2];
            for (int g : offered) {
                keep.erase(g);
                offeredList += (offeredList.empty() ? "" : ",") + std::to_string(g);
                for (const auto& p : pairs) {   // its whole size, for the notice (once a boot)
                    if (p.group != g || !sdHasFiles(p.src, p.skipDirs)) continue;
                    const int k = sdReturnGroup(g, p.relocate) ? 1 : 0;
                    if (names[k].find(groupName(g)) == std::string::npos)
                        names[k] += (names[k].empty() ? "" : ", ") + std::string(groupName(g));
                    bytes[k] += sdTreeBytes(p.src, p.skipDirs, p.skipExts, p.skipTopExts, UINT64_MAX / 2);
                }
            }
            property_set(kEmuSdOfferedProp, offeredList.c_str());
            if (!names[0].empty()) {
                ALOGW("sdmove: after a game: %s has %llu bytes of new files: offered, not moved", names[0].c_str(),
                      (unsigned long long)bytes[0]);
                char line1[256];
                snprintf(line1, sizeof(line1), trDyn("%s: %s of new files"), names[0].c_str(), nanofilejob::sizeText(bytes[0]).c_str());
                showXmbMessage(line1, trDyn("Move them with Game Settings > Move Emulator Files to microSD."), 480);
            }
            if (!names[1].empty()) {
                ALOGW("sdmove: after a game: %s has %llu bytes on the microSD card from an earlier move: offered, not copied back",
                      names[1].c_str(), (unsigned long long)bytes[1]);
                char line1[256];
                snprintf(line1, sizeof(line1), trDyn("%s: %s are still on the microSD card"), names[1].c_str(),
                         nanofilejob::sizeText(bytes[1]).c_str());
                showXmbMessage(line1, trDyn("Bring them back with Game Settings > Move Emulator Files to microSD."), 480);
            }
        }
        for (const auto& gp : kGroupPkg) {
            if (keep.count(gp.first)) continue;
            mFileJobStopPkgs.erase(std::remove(mFileJobStopPkgs.begin(), mFileJobStopPkgs.end(), std::string(gp.second)),
                                   mFileJobStopPkgs.end());
        }
        if (!keep.count(kGroupRetroArch)) mSdMoveRaIncluded = false;
        pairs.erase(std::remove_if(pairs.begin(), pairs.end(), [&](const FileCopyPair& p) { return !keep.count(p.group); }),
                    pairs.end());
    }
    if (pairs.empty()) {
        mFileJobStopPkgs.clear();
        // Not after a card-out notice (it would take its place, and it is not so for that emulator).
        if (!mSdMoveAdopt && !saidCardOut) sdMoveNotice(trDyn("The emulator settings are already on the microSD card."));
        return;
    }
    for (auto& p : pairs) {
        // Only from where the emulator keeps its own files: its settings name the folder, and root
        // must not take (or delete) another program's files on their word. The engine checks the
        // root again when it runs.
        p.srcRoot = sdSourceRoot(p.src, groupPkg(p.group));
        const bool notJustSaves = p.group == kGroupSeedless && !sdUnder(sdCanon(p.src), appdef::kSeedlessUserDir)
                                  && !seedlessSavesOnly(p.src);
        if (!p.srcRoot.empty() && !(p.move && sdTooBroad(p.src, false)) && !notJustSaves) continue;
        ALOGW("sdmove: %s is not a folder emulator files are moved from", p.src.c_str());
        char msg[600];
        snprintf(msg, sizeof(msg), trDyn("%s holds more than emulator settings, so nothing was moved. Give the emulator a folder of its own first."),
                 sdShown(p.src).c_str());
        mFileJobStopPkgs.clear();
        mSdMoveRaIncluded = false;
        mEmuMoveRefused = true;
        if (mSdMoveAuto) { sdMoveNotice(msg); return; }
        feInfoDialog("Move Emulator Files to microSD", msg);
        if (mEmuSdAdoptingId.empty()) mPs3DlgKeepOpen = true;   // opened from the confirm dialog's accept
        return;
    }
    mFileJobBackupRoot = backup;
    // What waits for this move from the overlay (overlayLaunchWaits): the programs whose files move.
    mEmuMovingPkgs = mFileJobStopPkgs;
    if (!fileCopyStart(4, "Move Emulator Files to microSD", std::move(pairs))) {
        mEmuMoveRefused = true;
        mFileJobStopPkgs.clear();
        mEmuMovingPkgs.clear();
        mSdMoveRaIncluded = false;
    } else {
        if (mEmuMoveLockFd >= 0) close(mEmuMoveLockFd);
        mEmuMoveLockFd = moveLock.fd;   // until the move ends (sdMoveFinish), or this process does
        moveLock.fd = -1;
    }
    // Setup draws the progress itself; the look after a game shows none.
    if (mFileJobKind == 4 && ((mSdMoveAuto && !mSdMoveAdopt) || mSdMoveQuiet)) mScrapeProgActive = false;
    if (mFileJobKind == 4 && mSdMoveQuiet) mSdMoveQuietJob = true;
}

// Setup, Keep emulator files on the microSD card: true when a move job started. The card's own
// settings first (a reinstall gets them back), then the move, which also points the emulators the
// card has folders for at them.
bool NanoMenu::emuMoveAuto() {
    const std::string sd = emuSdSlotCard();
    if (sd.empty()) return false;
    property_set(kEmuSdProp, "1");
    mSdMoveRoot = sd;
    // Adopted once the move is done (the home doesn't again). Its sync read the serial: not known, it is
    // another card than the one synced, and the home looks at it (emuSdTick).
    if (!sdCardKey(sd, false, &mEmuSdAdoptingId)) { mEmuSdAdoptingId.clear(); return false; }
    emuMoveStart();
    if (mFileJobKind != 4) emuSdAdoptDone(!mEmuMoveBusy && !mEmuMoveRefused);
    return mFileJobKind == 4;
}

static void emuRepointAbsent(const std::string& card, const std::function<bool(const std::string&)>& installed,
                             std::set<std::pair<std::string, std::pair<std::string, std::string>>>* grants);
static void emuCardLinksForm(const std::string& id);
static std::string sdRepointFor(const std::string& pkg, const std::string& text, const std::string& id);

// The settings sync for a card on a thread of its own (a first sync can copy many files);
// mEmuSyncRunning until it is done. adopt: a card adopted, what names a card that is out first.
void NanoMenu::emuSettingsSyncAsync(const std::string& card, bool appWins, bool adopt) {
    mEmuSyncRunning++;
    std::thread([this, card, appWins, adopt]() {
        nanoThreadNormalPriority();   // not the render thread's real-time priority, nor its children's
        sdCardSerialRead(card);   // also when the sync stops before it asks: setup adopts the card next (emuMoveAuto)
        mEmuSyncRestored += emuSettingsSync(card, std::string(), false, appWins, adopt);
        mEmuSyncRunning--;
        mEmuSyncDone = true;   // the home looks at once (an adoption's move waits on it)
    }).detach();
}

// ---------------------------------------------------------------------------
// Emulator files kept on the card (kEmuSdProp, set by a move or by setup): the settings in app
// folders kept in step with the card's copies (NanoEmuSync.cpp), and a card that comes in adopted:
// the emulators it has folders for are pointed at them, the others' files move to it.
// ---------------------------------------------------------------------------

static const char* const kEmuSyncBase = "/data/system/nano_emu_sync.txt";
// Folder grants the settings that came from the card need, not yet given (pkg, volume, folder per line).
static const char* const kEmuSyncGrants = "/data/system/nano_emu_grants.txt";
// A game is starting: a sync running in either Nano stops between files so the game's own goes first.
// Its value is when it was asked (uptime ms); an ask older than a few seconds (a launch that gave up
// waiting) no longer stops anything.
static const char* const kEmuSyncStopProp = "sys.gammaos.nano.emu_sync_stop";
static bool emuSyncStopAsked() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(kEmuSyncStopProp, v, "0");
    const long long at = atoll(v);
    return at > 0 && (long long)uptimeMillis() - at < 5000;
}
// Asked again once the last ask has expired (a file that takes longer to copy): call it until the sync ends.
void NanoMenu::emuSyncAskStop() {
    if (!emuSyncStopAsked()) property_set(kEmuSyncStopProp, std::to_string(uptimeMillis()).c_str());
}
static std::mutex sEmuSyncMutex;   // the home and a worker thread: one sync at a time

bool NanoMenu::emuSdMode() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(kEmuSdProp, v, "");
    if (v[0]) return v[0] == '1';
    // Moved by a build before the setting: RetroArch's folder on a card says so.
    property_get("persist.gammaos.retroarch.dir", v, "");
    const bool moved = strncmp(v, "/storage/", 9) == 0 && strncmp(v, "/storage/emulated/", 18) != 0 &&
                       strstr(v, "/emulator_config/") != nullptr;
    if (moved) property_set(kEmuSdProp, "1");
    return moved;
}

// A file's modification time and size in one number, -1 when there is no file.
static int64_t sdSyncStamp(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    return emusync::fileStamp(st.st_mtim.tv_sec, st.st_mtim.tv_nsec, st.st_size);
}

// The files under dir (relative), not below its top-level skip folders, never through a link.
static void sdSyncList(const std::string& dir, const std::string& rel, const std::vector<std::string>& skip,
                       std::set<std::string>* out, int depth = 0) {
    if (depth > 8) return;
    DIR* d = opendir((rel.empty() ? dir : dir + "/" + rel).c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n == "." || n == ".." || emusync::skipFile(n)) continue;
        if (rel.empty() && std::find(skip.begin(), skip.end(), n) != skip.end()) continue;
        const std::string r = rel.empty() ? n : rel + "/" + n;
        struct stat st;
        if (lstat((dir + "/" + r).c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) sdSyncList(dir, r, skip, out, depth + 1);
        else if (S_ISREG(st.st_mode)) out->insert(r);
    }
    closedir(d);
}

// The folders of path inside an app's folder that are missing, made as the app's (owner of the
// folder above); *made the topmost one made, for its label.
static bool sdAppMkdirs(const std::string& appRoot, const std::string& dir, std::string* made) {
    if (dir.compare(0, appRoot.size(), appRoot) != 0) return false;
    struct stat st;
    if (lstat(appRoot.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;   // not installed, or a link
    std::string cur = appRoot;
    for (size_t p = appRoot.size(); p < dir.size();) {
        const size_t q = dir.find('/', p + 1);
        const std::string next = dir.substr(0, q == std::string::npos ? dir.size() : q);
        struct stat ps, ns;
        if (lstat(next.c_str(), &ns) == 0) {
            if (!S_ISDIR(ns.st_mode)) return false;   // a link or a file in the way: never written through
        } else {
            if (lstat(cur.c_str(), &ps) != 0 || mkdir(next.c_str(), 0771) != 0) return false;
            if (lchown(next.c_str(), ps.st_uid, ps.st_gid) != 0) ALOGW("emusync: chown %s failed", next.c_str());
            if (made && made->empty()) *made = next;
        }
        cur = next;
        p = q == std::string::npos ? dir.size() : q;
    }
    return true;
}

// Every folder from appRoot down to path's is a folder, not a link (the app controls its folder:
// root never deletes or writes through one of its links).
static bool sdAppPathSafe(const std::string& appRoot, const std::string& path) {
    if (path.compare(0, appRoot.size() + 1, appRoot + "/") != 0) return false;
    for (size_t p = path.find('/', appRoot.size() + 1); p != std::string::npos; p = path.find('/', p + 1)) {
        struct stat st;
        if (lstat(path.substr(0, p).c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    }
    return true;
}

// sdWriteFile, on the disk before it takes the old one's place (a card pulled out soon after keeps
// the old file or the new one, never part of it).
static bool sdWriteFileSync(const std::string& path, const std::string& text) {
    return sdWriteFile(path, text, atomicfile::Sync::Folder);
}

// A safety copy of a card file beside it (WatermelonDS's layouts): <path>.bak, or a dated name when an
// earlier copy holds something else, which is never written over (sdadopt::keepName).
static bool sdKeepCopy(const std::string& path, const std::string& text) {
    const std::string name = sdadopt::keepName(path, text, time(nullptr));
    if (name.empty() || !sdWriteFileSync(name, text)) return false;
    ALOGI("emusync: kept %s", name.c_str());
    return true;
}

// A volume that is not in: its emulator_config is named in settings only because they came from it.
static bool sdVolumeAbsent(const std::string& id) {
    return nanoplat::get().volumes->absent(id);
}

// The folder grants settings name that Nano may give again (NanoNetBridge allows these apps only,
// and no protected folder).
static void sdGrantsFrom(const char* pkg, const std::string& text, const std::string& cardId,
                         std::set<std::pair<std::string, std::pair<std::string, std::string>>>* out) {
    // ARMSX2, Dolphin and Joey64 list a ROM folder only while its grant is held (romseed49, joey64def49):
    // settings that come back from a card name grants of the old install (review51).
    static const char* const kApps[] = {kHakuxPkg, kAzaharPkg, kSeedlessPkg, kWatermelonPkg, kScummvmPkg,
                                        kArmsx2Pkg, kDolphinPkg, "com.joeysretro.joey64"};
    if (std::none_of(std::begin(kApps), std::end(kApps), [&](const char* a) { return strcmp(pkg, a) == 0; })) return;
    for (const auto& u : emusync::treeUris(text))
        if (u.first == cardId || u.first == "primary") out->insert({pkg, u});
}

// text's line that starts with key: where it starts and ends (its newline left out), npos when none.
static std::pair<size_t, size_t> sdKeyLine(const std::string& text, const std::string& key) {
    for (size_t pos = 0; pos < text.size();) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        if (text.compare(pos, key.size(), key) == 0) return {pos, end};
        pos = end + 1;
    }
    return {std::string::npos, std::string::npos};
}

// t (a card copy going into the app at path) with the app's own folder setting of a whole-folder
// emulator (Vita3K's pref-path, Azahar's CITRA_DIRECTORY: internalonly-1) instead of the card's;
// app: the app's copy now. Only an adoption's sync takes the card's: the move after it brings the
// folder back or points the emulator, and says so (internalonly-2). Else a fresh install whose
// Vita3K first started on its own folder would be moved silently onto the card's folder by the next
// sync (the card's copy wins with no base), and what was installed there would vanish from view.
static std::string sdKeepWholeFolder(const std::string& pkg, const std::string& path, const std::string& t,
                                     const std::string& app) {
    if (pkg == kVita3kPkg && path == kVita3kConfig) {
        static const char kKey[] = "pref-path:";
        const auto a = sdKeyLine(app, kKey), c = sdKeyLine(t, kKey);
        std::string out = t;
        if (a.first == std::string::npos) {   // none: Vita3K's own default, as the app has it
            if (c.first != std::string::npos) out.erase(c.first, std::min(c.second + 1, out.size()) - c.first);
            return out;
        }
        if (c.first == std::string::npos) return vita3kSetPrefPath(t, vita3kPrefPath(app));
        return out.replace(c.first, c.second - c.first, app.substr(a.first, a.second - a.first));
    }
    if (pkg == kAzaharPkg && path == kAzaharPrefs) {
        std::string out = t;
        for (const char* key : {"CITRA_DIRECTORY", "LIME3DS_DIRECTORY"}) {
            const std::string v = sdPrefsGet(app, key);
            if (v.empty()) sdPrefsRemove(&out, key);
            else if (!sdPrefsSet(&out, key, v)) return t;
        }
        return out;
    }
    return t;
}

// Keeps the settings in app folders in step with the card's copies (all emulators, or onlyPkg's).
// launching: onlyPkg is about to start, so it is stopped first if the card's copies change it (and
// nothing waits for a sync already running); any other emulator that is running gets nothing from
// the card until it is not. appWins: files never synced with this card go to it, not from it.
// adopt: a card adopted, what names a card that is out pointed at it first. Returns how many files
// came into apps.
int NanoMenu::emuSettingsSync(const std::string& card, const std::string& onlyPkg, bool launching, bool appWins,
                              bool adopt) {
    if (card.empty() || (!launching && biosWorkerBusy())) return 0;   // a BIOS install writes emulator settings too
    std::unique_lock<std::mutex> lk(sEmuSyncMutex, std::defer_lock);
    // And one at a time across the two Nano processes (the home, the resident overlay).
    const int lockFd = open("/data/system/nano_emu_sync.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (lockFd < 0) return 0;
    struct LockEnd { int fd; ~LockEnd() { close(fd); } } lockEnd{lockFd};
    if (launching) {
        // A sync running is asked to stop between files and waited for a moment.
        property_set(kEmuSyncStopProp, std::to_string(uptimeMillis()).c_str());
        bool got = false;
        for (int i = 0; i < 100 && !got; i++) {
            if (lk.try_lock()) {
                got = flock(lockFd, LOCK_EX | LOCK_NB) == 0;
                if (!got) lk.unlock();
            }
            if (!got) usleep(20000);
        }
        if (!got) return 0;   // the sync holding it stops at its next file (and says so)
        property_set(kEmuSyncStopProp, "0");
    } else {
        lk.lock();
        if (flock(lockFd, LOCK_EX) != 0) return 0;
    }
    // Not while a move rewrites the same settings, in this Nano or the other (emuMoveLock).
    const int moveFd = open(kEmuMoveLock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (moveFd < 0 || flock(moveFd, LOCK_SH | LOCK_NB) != 0) {
        if (moveFd >= 0) close(moveFd);
        return 0;
    }
    LockEnd moveEnd{moveFd};
    std::map<std::string, bool> installedPkgs;
    auto installed = [&](const std::string& pkg) {
        auto it = installedPkgs.find(pkg);
        return it != installedPkgs.end() ? it->second : (installedPkgs[pkg] = packageInstalled(pkg));
    };
    std::set<std::pair<std::string, std::pair<std::string, std::string>>> grants;
    std::string grantsText;   // those not given before, tried again
    sdReadFile(kEmuSyncGrants, &grantsText);
    for (size_t p = 0; p < grantsText.size();) {
        size_t nl = grantsText.find('\n', p);
        if (nl == std::string::npos) nl = grantsText.size();
        const std::string l = grantsText.substr(p, nl - p);
        p = nl + 1;
        const size_t t1 = l.find('\t'), t2 = t1 == std::string::npos ? t1 : l.find('\t', t1 + 1);
        if (t2 != std::string::npos) grants.insert({l.substr(0, t1), {l.substr(t1 + 1, t2 - t1 - 1), l.substr(t2 + 1)}});
    }
    if (adopt) emuRepointAbsent(card, installed, &grants);
    const std::string cardId = card.substr(card.find_last_of('/') + 1);
    emuCardLinksForm(cardId);   // before the emulator starts: its links name the card as it allows
    const uint64_t cardTag = emusync::hash(cardId);
    std::string cardKey;
    sdCardKey(card, true, &cardKey);
    char appWinsCard[PROPERTY_VALUE_MAX] = {}, adoptedBefore[PROPERTY_VALUE_MAX] = {};
    property_get(kEmuSdAppWinsProp, appWinsCard, "");
    property_get(kEmuSdCardProp, adoptedBefore, "");
    appWins = appWins || emusync::sameCard(cardKey, appWinsCard);
    bool skipped = false;   // a file left for next time
    // The card itself, not the empty folder it was mounted on (another file system).
    struct stat cardSt;
    if (stat(card.c_str(), &cardSt) != 0 || !S_ISDIR(cardSt.st_mode)) return 0;
    auto cardThere = [&]() {
        struct stat cs;
        std::string now;   // nor another card put in its place meanwhile, at the same path
        return stat(card.c_str(), &cs) == 0 && S_ISDIR(cs.st_mode) && cs.st_dev == cardSt.st_dev
               && sdCardKey(card, false, &now) && now == cardKey;
    };
    std::string text;
    sdReadFile(kEmuSyncBase, &text);
    emusync::Base base = emusync::baseLoad(text);
    emusync::Base before = base;   // as the file has it
    auto saveBase = [&]() {
        if (base == before) return;
        const std::string tmp = std::string(kEmuSyncBase) + ".tmp";
        if (!sdWriteFileSync(tmp, emusync::baseSave(base))) return;
        chmod(tmp.c_str(), 0600);
        if (rename(tmp.c_str(), kEmuSyncBase) != 0) return;
        before = base;
        const int dfd = open("/data/system", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dfd >= 0) { fsync(dfd); close(dfd); }
    };
    // Another card with the adopted one's id (every Cube names its card ...0001; review 729): by the other
    // card's records its files would go over the emulators' and the ones it lacks be deleted there.
    switch (emusync::cardSync(base, cardKey, adoptedBefore, adopt)) {
        case emusync::CardSync::Go: break;
        case emusync::CardSync::Forget:
            ALOGI("emusync: %s is another card than the one synced under its name: taken as never synced", cardKey.c_str());
            emusync::forgetCard(&base, cardKey);
            break;
        case emusync::CardSync::Refuse:
            ALOGW("emusync: %s is not the card adopted: not synced", cardKey.c_str());
            if (emusync::sameCard(cardKey, adoptedBefore)) property_set(kEmuSdCardProp, "");   // the home asks (emuSdTick)
            return 0;
    }
    if (!emusync::cardMarked(base, cardKey)) {   // the first time with its serial: whose records these are, at once
        emusync::markCard(&base, cardKey);
        saveBase();
    }
    // Adopted by a build before: from now on by its serial too, once the records say so.
    if (cardId == adoptedBefore && cardKey != cardId && base == before) property_set(kEmuSdCardProp, cardKey.c_str());
    auto run = [](const std::vector<std::string>& a, std::string* o, int t) { return runArgv(a, o, t); };
    std::set<std::string> stopped;
    std::map<std::string, bool> remade;   // app folder -> made again since this card's last sync
    std::map<std::string, int64_t> folderIds;   // app folder -> its inode now
    std::set<std::string> held;   // app folders something was not brought into this time
    int restoredFiles = 0;
    bool stopEarly = false;
    for (const auto& it : emusync::items()) {
        if (stopEarly) break;
        if (!onlyPkg.empty() && onlyPkg != it.pkg) continue;
        if (launching && it.many) continue;   // the game waits for this: left to the home screen's syncs
        if (!installed(it.pkg)) continue;
        const std::string appRoot = it.media ? std::string("/data/media/0/Android/data/") + it.pkg + "/files"
                                             : std::string("/data/data/") + it.pkg;
        struct stat rst;
        if (lstat(appRoot.c_str(), &rst) != 0 || !S_ISDIR(rst.st_mode)) continue;   // never started (media), or a link
        // An app installed again has a folder of its own: its files are not the ones this card's
        // last sync saw, so the card's copies win as on a card never synced.
        // The new folder counts as seen once everything came into it (below).
        if (!remade.count(appRoot)) {
            auto idIt = base.find(emusync::baseKey(cardId, "\x1e", appRoot));
            remade[appRoot] = idIt != base.end() && idIt->second.app != (int64_t)rst.st_ino;
            folderIds[appRoot] = (int64_t)rst.st_ino;
        }
        const std::string app = emusync::appPath(it), cardDir = emusync::cardPath(card, it);
        if (!sdNoLinkUnder(card, cardDir + "/x")) {   // a link, or a file in the way
            struct stat ls;
            if (lstat(cardDir.c_str(), &ls) != 0 || !S_ISREG(ls.st_mode) || !sdNoLinkUnder(card, cardDir)) {
                skipped = true;
                held.insert(appRoot);
                continue;
            }
        }
        struct stat ast, cst;
        const bool appIsFile = lstat(app.c_str(), &ast) == 0 && S_ISREG(ast.st_mode);
        const bool cardIsFile = lstat(cardDir.c_str(), &cst) == 0 && S_ISREG(cst.st_mode);
        const bool single = strchr(it.rel, '.') != nullptr || appIsFile || cardIsFile;   // a file, not a folder
        std::set<std::string> rels;
        if (single) rels.insert("");
        else {
            sdSyncList(app, std::string(), it.skip, &rels);
            if (it.many) {   // what the app unpacked from its package is its own, not the user's
                std::vector<std::string> list(rels.begin(), rels.end());
                std::vector<int64_t> mtimes;
                for (const auto& r : list) {
                    struct stat fst;
                    mtimes.push_back(lstat((app + "/" + r).c_str(), &fst) == 0 ? (int64_t)fst.st_mtime : 0);
                }
                for (size_t i : emusync::unpackedTogether(mtimes)) rels.erase(list[i]);
            }
            sdSyncList(cardDir, std::string(), it.skip, &rels);
            const std::string prefix = emusync::baseKey(cardId, it.emu, it.rel) + "/";
            for (const auto& kv : base)   // deleted on both sides since: their entries go below
                if (kv.first.compare(0, prefix.size(), prefix) == 0) rels.insert(kv.first.substr(prefix.size()));
        }
        // A setting standing for what the app unpacked that is not there (Dolphin's sysDirectoryVersion
        // with no files/Sys, which an earlier card copy brought into a fresh Dolphin: test 43's missing
        // GameCube fonts): dropped from the app's copy before anything is compared, so the app unpacks
        // it at its next start and the card gets the copy without it. Never into an app that is running.
        for (const auto& r : rels) {
            const std::string rel = r.empty() ? it.rel : std::string(it.rel) + "/" + r;
            if (!emusync::hasLocalKeys(it.pkg, rel)) continue;
            const std::string a = r.empty() ? app : app + "/" + r;
            std::string ta;
            if (!nanobios::appFileRead(a, &ta) || !emusync::staleLocalKey(it.pkg, rel, ta, [&](const std::string& p) {
                    return access((appRoot + "/" + p).c_str(), F_OK) == 0;
                }))
                continue;
            if (sdPkgRunning(it.pkg) || !sdAppPathSafe(appRoot, a)) continue;   // tried again next sync
            if (nanobios::appFileWrite(a, emusync::dropLocalKeys(it.pkg, rel, ta), run))
                ALOGI("emusync: %s %s named what %s has not unpacked: dropped, it unpacks it at its next start",
                      it.emu, rel.c_str(), it.pkg);
        }
        struct File { std::string rel, a, c, key; int64_t sa, sc; bool noCardDir; };
        auto missing = [](const std::string& p) {   // not there for sure, rather than unreadable
            struct stat ms;
            return lstat(p.c_str(), &ms) != 0 && errno == ENOENT;
        };
        std::vector<File> files;
        size_t baseApp = 0, baseCard = 0, nowApp = 0, nowCard = 0;
        std::string dirChecked;   // the folder on the card looked at last (rels are in order)
        bool dirOk = true, dirGone = false;
        for (const auto& r : rels) {
            File f{r, r.empty() ? app : app + "/" + r, r.empty() ? cardDir : cardDir + "/" + r,
                   emusync::baseKey(cardId, it.emu, r.empty() ? it.rel : std::string(it.rel) + "/" + r), 0, 0, false};
            const std::string cdir = f.c.substr(0, f.c.find_last_of('/'));
            if (cdir != dirChecked) { dirChecked = cdir; dirOk = sdNoLinkUnder(card, f.c); dirGone = missing(cdir); }
            f.noCardDir = dirGone;
            if (!dirOk) { skipped = true; held.insert(appRoot); continue; }   // a synced folder is a link now
            f.sa = sdSyncStamp(f.a);
            f.sc = sdSyncStamp(f.c);
            // SharedPreferences sets the old file aside as .bak while it writes: neither there nor gone. Any other
            // file too: Vita3K's config.yml renamed by the player is not taken for lost and brought back from the
            // card, so Vita3K makes a new one, and that goes to the card.
            if (f.sa < 0 && access((f.a + ".bak").c_str(), F_OK) == 0) { skipped = true; held.insert(appRoot); continue; }
            auto b = base.find(f.key);
            if (b != base.end()) { baseApp += b->second.app >= 0; baseCard += b->second.card >= 0; }
            nowApp += f.sa >= 0;
            nowCard += f.sc >= 0;
            files.push_back(f);
        }
        // All of one side's files gone at once is not the user deleting them: an app installed
        // again or cleared, a folder deleted on the card or a card that can't be read. The other
        // side's are what is left, taken as on a card never synced.
        const bool emptied = (baseApp > 0 && nowApp == 0) || (baseCard > 0 && nowCard == 0);
        const bool reset = remade[appRoot] || emptied;
        // Their records are blanked first, and at once: a sync that ends half way (a game started, no power, the card
        // full) would leave a side with some files back, and by the old records the others would be ones
        // deleted there. So too a folder inside it that is gone from the card: a file kept and sent back makes
        // the folder again. Only for what is gone for sure: a card pulled out or unreadable is as recorded.
        // Blank, not erased (recordCounts): of the profiles RetroArch got from the card in one go, only their
        // key still says they are the player's (unpackedTogether leaves them out above).
        std::vector<std::string> forget;
        for (const auto& f : files) {
            const auto b = base.find(f.key);
            if ((emptied || f.noCardDir) && b != base.end() && b->second != emusync::State{} &&
                (f.sa >= 0 || missing(f.a)) && (f.sc >= 0 || missing(f.c)))
                forget.push_back(f.key);
        }
        if (!forget.empty() && cardThere()) {
            for (const auto& k : forget) base[k] = emusync::State{};
            saveBase();
        }
        for (const auto& f : files) {
            if (!launching && emuSyncStopAsked()) {   // every sync running stops (the request expires)
                stopEarly = true;
                break;
            }
            auto b = base.find(f.key);
            bool haveBase = b != base.end() && !reset && emusync::recordCounts(b->second, f.sc);
            const std::string rel = f.rel.empty() ? it.rel : std::string(it.rel) + "/" + f.rel;
            std::string cardText;
            bool cardRead = false;
            // A card copy whose time alone moved (its contents as synced: a FAT card's times are local) is unchanged.
            if (haveBase && f.sc >= 0 && f.sc != b->second.card && b->second.hash != 0) {
                cardRead = sdReadFile(f.c, &cardText);
                if (cardRead) {
                    emusync::cardContents(&b->second, f.sc, cardText);   // a record of an earlier build
                    emusync::cardContents(&b->second, f.sc, emusync::dropLocalKeys(it.pkg, rel, cardText));
                }
            }
            const std::string ownerKey = emusync::baseKey(std::string(), it.emu, rel);
            auto owner = base.find(ownerKey);
            // The app's copy came from another card's sync, unchanged since: not this device's change,
            // so this card's copy wins as on a card never synced.
            const bool fromOtherCard =
                owner != base.end() && owner->second.hash != cardTag && f.sa >= 0 && owner->second.app == f.sa;
            if (fromOtherCard) haveBase = false;
            // Deleted on the card: an app's copy whose time alone moved, or a local key in it, is unchanged,
            // and is deleted too. One with other contents is kept (decide).
            const bool goneThere = haveBase && f.sc < 0 && b->second.card >= 0;
            if (goneThere && f.sa >= 0 && f.sa != b->second.app && b->second.hash != 0) {
                std::string ta;
                if (nanobios::appFileRead(f.a, &ta)) {
                    emusync::appContents(&b->second, f.sa, ta);   // a record of an earlier build
                    emusync::appContents(&b->second, f.sa, emusync::dropLocalKeys(it.pkg, rel, ta));
                }
            }
            emusync::Act act = emusync::decide(haveBase, haveBase ? b->second.app : -1, haveBase ? b->second.card : -1,
                                               f.sa, f.sc, appWins);
            if (!haveBase && f.sa >= 0 && f.sc >= 0 && (act == emusync::Act::ToApp || act == emusync::Act::ToCard)) {
                std::string ta;   // never synced: the same settings need nothing
                if (!cardRead) cardRead = sdReadFile(f.c, &cardText);
                if (cardRead && nanobios::appFileRead(f.a, &ta)) {
                    std::string tc = sdRepointFor(it.pkg, cardText, cardId);
                    if (!adopt && emusync::wholeInternalFor(it.pkg)) tc = sdKeepWholeFolder(it.pkg, f.a, tc, ta);
                    if (emusync::dropLocalKeys(it.pkg, rel, ta) == emusync::dropLocalKeys(it.pkg, rel, tc)) act = emusync::Act::None;
                }
            }
            // WatermelonDS's layouts: a card copy that is not a JSON list (empty, cut short, broken on a
            // PC) would leave it with none. Its own list goes to the card instead, the card's kept as .bak.
            bool cardBroken = false;
            if (it.byId && act == emusync::Act::ToApp) {
                std::string ta;
                if (!cardRead) cardRead = sdReadFile(f.c, &cardText);
                const bool broken = cardRead && sdSyncStamp(f.c) == f.sc && !emusync::isJsonList(cardText);
                if (broken && (f.sa < 0 || !nanobios::appFileRead(f.a, &ta) || !emusync::cardListBroken(it, cardText, ta))) {
                    // WatermelonDS has no list of its own yet (installed again, cleared): the card's stays as
                    // it is and out of the app. Counted as never synced, it becomes the .bak once there is one.
                    ALOGW("emusync: %s %s on the card is not a JSON list: left there, not copied", it.emu, it.rel);
                    base.erase(f.key);
                    continue;
                }
                if (broken) {
                    ALOGW("emusync: %s %s on the card is not a JSON list: the app's copy goes there, the card's kept as .bak",
                          it.emu, it.rel);
                    act = emusync::Act::ToCard;
                    cardBroken = true;
                }
            }
            // An empty, cut or broken settings file (the card pulled out while a PC wrote it, a slip in an edit)
            // would reset the emulator: it stays on the card, out of the app, and its record says so
            // (cardRefused): deleted there later, the app's copy goes to the card instead of being deleted too,
            // and the good file put back does not undo what the emulator changed since. The app folder is not
            // held for it: held, one made again would take every other file from the card at each sync, over
            // what was changed in the emulator since, for as long as this file is broken.
            if (act == emusync::Act::ToApp) {
                if (!cardRead) cardRead = sdReadFile(f.c, &cardText);
                if (cardRead && sdSyncStamp(f.c) == f.sc && emusync::settingsBroken(rel, cardText)) {
                    ALOGW("emusync: %s %s on the card is empty or broken: left there, not copied", it.emu, rel.c_str());
                    emusync::cardRefused(&base, f.key, haveBase);
                    skipped = true;
                    continue;
                }
            }
            // SharedPreferences sets the old file aside as .bak while it writes: not read meanwhile. A player's
            // own copy beside another file (Vita3K's config.yml.bak) stays there for good, and holds nothing up.
            if (act == emusync::Act::ToCard && nanobios::prefsBackupThere(f.a)) {
                skipped = true;
                held.insert(appRoot);
                continue;
            }
            const bool intoApp = act == emusync::Act::ToApp || act == emusync::Act::DeleteApp;
            // A game started meanwhile, or the card went (the file itself gone, not unreadable):
            // nothing goes into the apps.
            if (intoApp && !launching && property_get_bool("sys.gammaos.nano.app_launched", false)) { held.insert(appRoot); continue; }
            // Taken as deleted there (deleted here too, or sent back) only when it is gone for sure.
            if (act == emusync::Act::DeleteApp || (act == emusync::Act::ToCard && goneThere)) {
                struct stat cs;
                if (!missing(f.c) || !cardThere() || lstat(f.c.substr(0, f.c.find_last_of('/')).c_str(), &cs) != 0) { held.insert(appRoot); continue; }
            }
            // The card pulled out meanwhile: nothing is written where it was, or taken as deleted there. Nor does
            // what was read above go into the app: another card put in has the same path, and is asked about first.
            if (act != emusync::Act::None && !cardThere()) {
                skipped = true;
                held.insert(appRoot);
                continue;
            }
            if (intoApp && !stopped.count(it.pkg)) {
                if (sdPkgRunning(it.pkg)) {
                    if (!(launching && onlyPkg == it.pkg)) { held.insert(appRoot); continue; }   // later, once it has stopped
                    nanoseam::apps::forceStopWithin(it.pkg, 15000);   // it rewrites its settings when it closes
                }
                stopped.insert(it.pkg);
            }
            bool ok = true;
            bool merged = false;        // a scummvm.ini with the games only the app's copy had (or layouts)
            bool cardWritten = false;   // the card's copy too
            switch (act) {
                case emusync::Act::None: break;
                case emusync::Act::ToApp: {
                    if (!cardRead) cardRead = sdReadFile(f.c, &cardText);
                    // Read as it was (not mid-write), and no settings file the emulator could not read.
                    if (!cardRead || sdSyncStamp(f.c) != f.sc || emusync::settingsBroken(rel, cardText)) { ok = false; break; }
                    // What the app unpacked is its own: a card copy's word for it never comes in, and the
                    // app's own word stays while what it stands for is there (else Dolphin would unpack
                    // Sys again after every sync).
                    // A whole-folder emulator's folder only to one of this card's that holds its data (sdRepointFor).
                    std::string t = emusync::dropLocalKeys(it.pkg, rel, sdRepointFor(it.pkg, cardText, cardId));
                    // A whole-folder emulator keeps its own folder setting, but in an adoption (sdKeepWholeFolder).
                    if (!adopt && f.sa >= 0 && emusync::wholeInternalFor(it.pkg)) {
                        std::string appNow;
                        if (!nanobios::appFileRead(f.a, &appNow)) { ok = false; break; }
                        t = sdKeepWholeFolder(it.pkg, f.a, t, appNow);
                    }
                    if (emusync::hasLocalKeys(it.pkg, rel)) {
                        std::string appNow;
                        if (nanobios::appFileRead(f.a, &appNow) && !emusync::staleLocalKey(it.pkg, rel, appNow, [&](const std::string& p) {
                                return access((appRoot + "/" + p).c_str(), F_OK) == 0;
                            }))
                            t = emusync::keepLocalKeys(it.pkg, rel, t, appNow);
                    }
                    // scummvm.ini over a ScummVM copy that changed too (or was never synced on this card):
                    // the games only ScummVM's copy has are kept, and go to the card's copy as well.
                    // WatermelonDS's layouts likewise, by id.
                    const int64_t appBase = haveBase ? b->second.app : -1;
                    const bool games = emusync::keepsAppGames(it, haveBase, appBase, f.sa, fromOtherCard);
                    const bool entries = emusync::keepsAppEntries(it, haveBase, appBase, f.sa, fromOtherCard);
                    if (games || entries) {
                        std::string appText;
                        if (!nanobios::appFileRead(f.a, &appText)) { ok = false; break; }
                        bool replaced = false;   // a layout the app has too, the card's version going over it
                        const std::string m = games ? emusync::mergeGames(t, appText) : emusync::mergeById(t, appText, &replaced);
                        merged = m != t;
                        if (merged) t = m;
                        // The app's copy as it was, beside the card's, before that goes into the app.
                        if (replaced) {
                            if (!sdKeepCopy(f.c, appText)) { ok = false; break; }
                            ALOGI("emusync: %s %s: the app's copy as it was kept on the card as .bak", it.emu, it.rel);
                        }
                    }
                    std::string made;
                    // Labelled as the app's at once (a launch may end this process before the sync ends).
                    ok = sdAppMkdirs(appRoot, f.a.substr(0, f.a.find_last_of('/')), &made);
                    if (!made.empty()) sdRelabel(made, true, 60000);
                    // Through provisioning: a copy from before the player slots gets its players again.
                    ok = ok && nanohotkeys::restoreSettings(f.a, t, [&]() {
                        return sdAppPathSafe(appRoot, f.a) && sdSyncStamp(f.a) == f.sa && nanobios::appFileWrite(f.a, t, run);
                    }, nanohotkeys::provisionState());
                    if (ok) {
                        restoredFiles++;
                        sdGrantsFrom(it.pkg, t, cardId, &grants);
                    }
                    if (ok && merged) {
                        ALOGI("emusync: %s %s from the card, with the %s only the app's copy had", it.emu, it.rel,
                              games ? "games" : "entries");
                        // Else the card's copy lacks them until the emulator next writes its file.
                        if (sdSyncStamp(f.c) == f.sc && sdWriteFileSync(f.c, t)) {
                            cardText = t;
                            cardWritten = true;
                        }
                    }
                    break;
                }
                case emusync::Act::ToCard:
                    // A card copy WatermelonDS could not read: kept beside the one that goes over it.
                    if (cardBroken && !sdKeepCopy(f.c, cardText)) { ok = false; break; }
                    // Read as it was: a file the emulator writes in place is sent once it has written it.
                    ok = nanobios::appFileRead(f.a, &cardText) && sdSyncStamp(f.a) == f.sa
                         && sdSyncStamp(f.c) == f.sc && sdWriteFileSync(f.c, cardText) && cardThere();
                    cardRead = ok;
                    break;
                case emusync::Act::DeleteApp:
                    // Not one made again since it was looked at.
                    ok = sdAppPathSafe(appRoot, f.a) && sdSyncStamp(f.a) == f.sa && (unlink(f.a.c_str()) == 0 || errno == ENOENT);
                    if (ok && nanobios::prefsBackupThere(f.a)) unlink((f.a + ".bak").c_str());   // else it comes back
                    break;
                case emusync::Act::DeleteCard:
                    ok = sdSyncStamp(f.c) == f.sc && (unlink(f.c.c_str()) == 0 || errno == ENOENT) && cardThere();
                    break;
            }
            if (!ok) {
                ALOGW("emusync: %s: %s could not be brought in step", it.emu, rel.c_str());
                if (intoApp) held.insert(appRoot);
                skipped = true;
                continue;   // tried again next time
            }
            // The side that was read as it was then: a change since is sent next time. Merged games
            // the card's copy did not get: the app's copy counts as changed, so they go there next
            // time (or are merged again) rather than being lost to a later card edit.
            const bool none = act == emusync::Act::None;
            const int64_t na = act == emusync::Act::ToCard || none || (merged && !cardWritten) ? f.sa : sdSyncStamp(f.a);
            const int64_t nc = (act == emusync::Act::ToApp && !cardWritten) || none ? f.sc : sdSyncStamp(f.c);
            if (na < 0 && nc < 0) {
                base.erase(f.key);
            } else {
                emusync::State st{na, nc, 0};
                if (nc >= 0) {
                    b = base.find(f.key);
                    if (!cardRead && b != base.end() && b->second.card == nc && b->second.hash) st.hash = b->second.hash;
                    else if (cardRead || sdReadFile(f.c, &cardText)) st.hash = emusync::hash(emusync::dropLocalKeys(it.pkg, rel, cardText));
                }
                base[f.key] = st;
            }
            if (act == emusync::Act::ToApp) base[ownerKey] = {na, -1, cardTag};
            if (act != emusync::Act::None)
                ALOGI("emusync: %s %s %s", it.emu, rel.c_str(),
                      act == emusync::Act::ToApp ? "from the card"
                      : act != emusync::Act::ToCard ? "deleted"
                      : goneThere ? "deleted on the card, but changed in the emulator since: kept, back to the card"
                                  : "to the card");
        }
    }
    // An app folder made again counts as this card's once all came into it; until then its files
    // are still taken as never synced (else its defaults would go over the card's copies).
    // Keep This Device's holds until every file of this card's has been synced once, or a few full
    // syncs have run (a file that always fails must not keep it on for good).
    // Not before the adoption's move went through: one that didn't is started again with it.
    static int sAppWinsSyncs = 0;
    char adoptedCard[PROPERTY_VALUE_MAX] = {};
    property_get(kEmuSdCardProp, adoptedCard, "");
    if (emusync::sameCard(cardKey, appWinsCard) && onlyPkg.empty() && !stopEarly && emusync::sameCard(cardKey, adoptedCard)) {
        if ((!skipped && held.empty()) || ++sAppWinsSyncs >= 5) {
            property_set(kEmuSdAppWinsProp, "");
            sAppWinsSyncs = 0;
        }
    }
    if (adopt && !stopEarly) mEmuSdAdoptSynced = true;
    if (!stopEarly)
        for (const auto& f : folderIds)
            if (!held.count(f.first)) base[emusync::baseKey(cardId, "\x1e", f.first)] = {f.second, -1, 0};
    // Settings from the card name folders as content:// grants the app must hold (a reinstall has
    // none). Those not given are kept to be tried again; a launch gives only its emulator's.
    std::string notGiven;
    for (const auto& g : grants) {
        if (!installed(g.first)) continue;
        if ((onlyPkg.empty() || onlyPkg == g.first) && (launching || !emuSyncStopAsked())
            && sdUriGrant(g.first.c_str(), g.second.first, g.second.second)) continue;
        notGiven += g.first + "\t" + g.second.first + "\t" + g.second.second + "\n";
    }
    if (notGiven != grantsText) {
        if (notGiven.empty()) unlink(kEmuSyncGrants);
        else if (sdWriteFileSync(kEmuSyncGrants, notGiven)) chmod(kEmuSyncGrants, 0600);
    }
    saveBase();
    return restoredFiles;
}

// A whole-folder emulator's user folder dir on a card (as its settings name it) holds that emulator's
// own data: for Azahar one of its own folders (azaharMoveParts), for Vita3K anything but app (the
// sync's copies of its settings, which share the folder an earlier build pointed it at) and dot names.
static bool sdWholeDataThere(const std::string& pkg, const std::string& dir) {
    const std::string raw = nanora::raRawPath(emusync::storageForm(dir));
    if (pkg == kAzaharPkg) {
        for (const auto& part : azaharMoveParts(raw, std::string("/x")))
            if (sdSpot(part.first) != emusync::Spot::Absent) return true;
        return false;
    }
    DIR* d = opendir(raw.c_str());
    if (!d) return false;
    bool any = false;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] != '.' && strcasecmp(e->d_name, "app") != 0) { any = true; break; }
    }
    closedir(d);
    return any;
}

// emusync::repoint for pkg's settings (text), but a whole-folder emulator's user folder (Vita3K's
// pref-path, Azahar's CITRA_DIRECTORY: internalonly-1) is pointed at this card's only when that folder
// holds the emulator's own data (a copy of the card that is out). Else the text is left as it is,
// naming the card that is out: the card-out case (internalonly-3), and the copy back runs when that
// card is in again. Pointed at an empty folder on this card (a new card, or another device's whose
// emulator_config holds only settings), the move would point the emulator at internal storage with
// none of its data, or copy back only the settings, and the card that is out would never be named again.
static std::string sdRepointFor(const std::string& pkg, const std::string& text, const std::string& id) {
    const std::string n = emusync::repoint(text, id, sdVolumeAbsent);
    if (n == text || !emusync::wholeInternalFor(pkg) || (pkg != kAzaharPkg && pkg != kVita3kPkg)) return n;
    std::string uri;
    const std::string was = pkg == kAzaharPkg ? azaharDir(text, &uri) : vita3kPrefPath(text);
    const std::string now = pkg == kAzaharPkg ? azaharDir(n, &uri) : vita3kPrefPath(n);
    if (now == was || now.empty() || sdWholeDataThere(pkg, now)) return n;
    ALOGW("emusync: %s's folder %s holds none of its files: its settings still name %s (a card that is out)", pkg.c_str(),
          now.c_str(), was.c_str());
    return text;
}

// hakuX's old whole-folder link pointed at the card folder target only when that holds a hard disk
// (an internal-only folder: hdd, hdd-*, .restore*), as a copy of the card that is out does. Else the
// link stays on the card that is out (hakuxhdd-3): pointed at an empty folder, the move would make
// `native` a real folder with no disk, and the disk on the card that is out would never be copied in.
static bool sdHakuxDiskThere(const std::string& target) {
    const emusync::InternalOnly* split = emusync::internalOnlyFor(kHakuxPkg);
    if (!split) return true;
    const std::string raw = nanora::raRawPath(emusync::storageForm(target));
    DIR* d = opendir(raw.c_str());
    if (!d) return false;
    bool disk = false;
    while (dirent* e = readdir(d)) {
        struct stat st;
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0 && emusync::staysInternal(*split, e->d_name)
            && lstat((raw + "/" + e->d_name).c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            disk = true;
            break;
        }
    }
    closedir(d);
    return disk;
}

// Dolphin's and hakuX's folders that are links to the card (the move makes them) pointed at
// to(their target, the app's package, whether it is hakuX's whole-folder link), when that is in card
// id's emulator_config (in either form, sdLinkTarget). Their folders are the apps' own: nothing
// through a link in them, and only a link into this card's emulator_config is made. The new link
// takes the old one's place in one rename.
static void emuCardLinks(const std::string& id,
                         const std::function<std::string(const std::string&, const std::string&, bool)>& to) {
    struct LinkDir { std::string appRoot, dir, pkg; };
    std::vector<std::pair<LinkDir, std::string>> links;   // folder, link name
    const LinkDir dolphin{"/data/media/0/Android/data/org.dolphinemu.dolphinemu", kDolphinUserDir, kDolphinPkg};
    for (const char* part : {"Config", "GameSettings", "StateSaves", "GC", "Wii", "Load", "ResourcePacks", "ScreenShots", "GBA"})
        links.push_back({dolphin, part});
    // hakuX: the whole-folder link of an earlier build (until its hard disk is copied to internal
    // storage), and the links of the parts that follow the card (hakuxhdd-1).
    const std::string hakux = kHakuxNative;
    const LinkDir hakuxApp{"/data/data/com.rfandango.haku_x", hakux.substr(0, hakux.find_last_of('/')), kHakuxPkg};
    links.push_back({hakuxApp, hakux.substr(hakux.find_last_of('/') + 1)});
    if (const emusync::InternalOnly* split = emusync::internalOnlyFor(kHakuxPkg))
        for (const auto& part : split->linked)
            links.push_back({{hakuxApp.appRoot, hakux, kHakuxPkg}, part});
    const std::string under = "/storage/" + id + "/emulator_config/";
    for (const auto& l : links) {
        const std::string path = l.first.dir + "/" + l.second;
        if (!sdAppPathSafe(l.first.appRoot, path)) continue;
        const int dfd = open(l.first.dir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (dfd < 0) continue;
        struct DirEnd { int fd; ~DirEnd() { close(fd); } } dirEnd{dfd};
        char buf[PATH_MAX];
        const ssize_t len = readlinkat(dfd, l.second.c_str(), buf, sizeof buf - 1);
        if (len <= 0) continue;
        buf[len] = 0;
        const std::string n = to(buf, l.first.pkg, path == hakux);
        const std::string ns = emusync::storageForm(n);
        if (n == buf || ns.compare(0, under.size(), under) != 0 || n.find("/.") != std::string::npos) continue;
        struct stat pst;
        if (fstat(dfd, &pst) != 0) continue;
        sdMkdirs(ns);
        struct stat tst;
        if (stat(n.c_str(), &tst) != 0 || !S_ISDIR(tst.st_mode)) continue;   // not there that way: left as it is
        const std::string tmp = l.second + ".nanolink";
        unlinkat(dfd, tmp.c_str(), 0);
        if (symlinkat(n.c_str(), dfd, tmp.c_str()) != 0 || renameat(dfd, tmp.c_str(), dfd, l.second.c_str()) != 0) {
            unlinkat(dfd, tmp.c_str(), 0);
            continue;
        }
        if (fchownat(dfd, l.second.c_str(), pst.st_uid, pst.st_gid, AT_SYMLINK_NOFOLLOW) != 0)
            ALOGW("emusync: chown %s failed", path.c_str());
        sdRelabel(path, false, 15000);
        ALOGI("emusync: %s now links to %s", path.c_str(), n.c_str());
    }
}

// A card adopted (or setup): what names the emulator_config folder of a card that is not in (a copy
// of the card with another id, the card this one replaced) names this card's instead, before the move
// looks at where each emulator keeps its files. The emulators' settings in their folders, Nano's own
// for RetroArch, the settings files on the card, and the links to it.
// The folder grants what was pointed at the card names go to grants (the sync gives them).
static void emuRepointAbsent(const std::string& card, const std::function<bool(const std::string&)>& installed,
                             std::set<std::pair<std::string, std::pair<std::string, std::string>>>* grants) {
    const std::string id = card.substr(card.find_last_of('/') + 1);
    std::vector<std::pair<std::string, std::string>> files;   // path, package
    for (const auto& it : emusync::items()) {
        if (it.many || !installed(it.pkg)) continue;
        const std::string app = emusync::appPath(it);
        std::set<std::string> rels;
        struct stat st;
        if (lstat(app.c_str(), &st) == 0 && S_ISREG(st.st_mode)) rels.insert("");
        else sdSyncList(app, std::string(), it.skip, &rels);
        for (const auto& r : rels) files.push_back({r.empty() ? app : app + "/" + r, it.pkg});
    }
    files.push_back({kPpssppMemstickFile, kPpssppPkg});
    files.push_back({kFlycastPrefs, kFlycastPkg});
    files.push_back({nanora::kRaDefCfgRaw, "com.retroarch.aarch64"});
    for (const auto& f : files) {
        std::string t;
        if (!nanobios::appFileRead(f.first, &t)) continue;
        if (sdRepointFor(f.second, t, id) == t) continue;
        sdStopIfRunning(f.second);
        if (!nanobios::appFileRead(f.first, &t)) continue;   // as the app left it when it stopped
        const std::string n = sdRepointFor(f.second, t, id);
        if (n == t) continue;
        auto run = [](const std::vector<std::string>& a, std::string* o, int t) { return runArgv(a, o, t); };
        if (!nanobios::appFileWrite(f.first, n, run)) { ALOGW("emusync: %s could not be pointed at the card", f.first.c_str()); continue; }
        sdGrantsFrom(f.second.c_str(), n, id, grants);
        ALOGI("emusync: %s now names this card", f.first.c_str());
    }
    char raDir[PROPERTY_VALUE_MAX] = {};
    property_get(nanora::kRaDirProp, raDir, "");
    const std::string raDirNow = emusync::repoint(raDir, id, sdVolumeAbsent);
    if (raDirNow != raDir) property_set(nanora::kRaDirProp, raDirNow.c_str());
    // The settings files kept on the card itself (Flycast's emu.cfg, ARMSX2's inis, RetroArch's configs).
    std::function<void(const std::string&, int)> walk = [&](const std::string& dir, int depth) {
        DIR* d = opendir(dir.c_str());
        if (!d) return;
        while (dirent* e = readdir(d)) {
            const std::string name = e->d_name, path = dir + "/" + name;
            if (name[0] == '.' || (depth == 1 && name == "app")) continue;   // app: the sync's copies
            struct stat st;
            if (lstat(path.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) { if (depth < 3) walk(path, depth + 1); continue; }
            const size_t dot = name.find_last_of('.');
            const std::string ext = dot == std::string::npos ? "" : name.substr(dot);
            // To the settings limit (bmapsize56): PPSSPP's ppsspp.ini names the card in its recent list.
            if (!S_ISREG(st.st_mode) || (uint64_t)st.st_size > appdef::kMaxSettingsFile
                || (ext != ".cfg" && ext != ".ini" && ext != ".txt" && ext != ".xml" && ext != ".yml" && ext != ".json"))
                continue;
            std::string t;
            if (!sdReadFile(path, &t)) continue;
            const std::string n = emusync::repoint(t, id, sdVolumeAbsent);
            if (n != t && sdWriteFileSync(path, n)) ALOGI("emusync: %s now names this card", path.c_str());
        }
        closedir(d);
    };
    struct stat cst;
    if (lstat((card + "/emulator_config").c_str(), &cst) == 0 && S_ISDIR(cst.st_mode)) walk(card + "/emulator_config", 0);
    // The links to a card that is not in name this one (and its own mount when it and the app allow it).
    // hakuX's old whole-folder link only to a folder that holds a hard disk (sdHakuxDiskThere).
    emuCardLinks(id, [&](const std::string& t, const std::string& pkg, bool whole) {
        const std::string n = emusync::repoint(t, id, sdVolumeAbsent);
        if (whole && n != t && !sdHakuxDiskThere(n)) {
            ALOGW("emusync: %s holds no hard disk of hakuX's: its folder still links to %s (a card that is out)", n.c_str(), t.c_str());
            return t;
        }
        return sdLinkTarget(n, pkg, t);
    });
}

// The links in Dolphin's and hakuX's folders to this card name it as the card and the app allow
// (sdLinkTarget): its own mount, or /storage/<id> (a card whose files the emulators cannot write
// there, or an app system_server gives no card groups, such as one signed with another key). Run
// before every emulator start, so a link is rewritten once the app changes. A build before this made
// /storage ones.
static void emuCardLinksForm(const std::string& id) {
    if (emusync::isVolumeId(id))
        emuCardLinks(id, [](const std::string& t, const std::string& pkg, bool) { return sdLinkTarget(t, pkg, t); });
}

// ---------------------------------------------------------------------------
// What waits while emulator files move (NanoMoveGate.h). Test 43: after a game the look for new
// emulator files moved 726 MB of hakuX's files with nothing on screen, and every overlay launch,
// Android Settings too, was refused for the 51 s it ran.
// ---------------------------------------------------------------------------

// An overlay launch waits: for a move that touches it (a game for any move or sync), for the card
// emulator files are kept on to mount (an emulator or a game), or, any launch, for the screens to be
// arranged again after a dock notice or a mode switch (dockArrangeWaiting).
bool NanoMenu::overlayLaunchWaits(const std::string& pkg, bool game) {
    const bool own = mFileJobKind == 4;
    const bool other = !own && (emuSdAdopting() || emuMoveRunning());
    if (nanomovegate::launchWaits(pkg, game, own, mEmuMovingPkgs, other)) return true;
    if (pkg == kAzaharPkg && sAzaharPointing.load()) return true;   // its folder is being set (emuMoveStart)
    if ((game || nanomovegate::isEmulatorPkg(pkg) || nanomovegate::isFrontendPkg(pkg)) && emuCardWaiting()) return true;
    return dockArrangeWaiting();
}

// Why an app opened on a screen of its own (startAppOnScreen) must not start now, as overlayLaunchCommand
// holds a launch: the English text to show, nullptr when it may start. Only said, never queued.
const char* NanoMenu::appStartHeld(const std::string& pkg) {
    if (biosWorkerBusy()) return "A BIOS install is running. Try again when it finishes.";
    if (!overlayLaunchWaits(pkg, false)) return nullptr;
    if (mFileJobKind == 4 || emuSdAdopting() || emuMoveRunning())
        return "Emulator files are moving to the microSD card. Try again when it finishes.";
    return "Please wait...";   // the card mounting, or the screens being arranged: seconds
}

// A microSD card's removable volume is there and not mounted yet; a USB drive on the dock, with the card
// out, is no reason to wait (review44 round 1: every launch waited the full 15 s), nor is another card
// that is mounted already. The firmware reads vold's public:<major>,<minor> nodes, Linux the session's
// volumes.json (nanoplat::Volumes::slotVolumePresent; W37-storage).
static bool sdSlotVolumeThere() {
    return nanoplat::get().volumes->slotVolumePresent();
}

// The card's own mount (the firmware's /mnt/media_rw/<card>, Linux's /storage/<card>) is a mount, not
// the empty directory made ready before the check (nanoplat::Volumes::rawMounted; W37-storage).
static bool sdRawMounted(const std::string& card) {
    return nanoplat::get().volumes->rawMounted(card);
}

// The card emulator files are kept on is still mounting: a launch waits for it, 15 s at most, once
// (nanomovegate::CardWait). The system says storage is ready seconds before a card mounts (test 43:
// 7.7 s), and an emulator started then finds the links to its folders on the card broken.
// With no card adopted (another card's adoption did not finish: emuSdAdoptBegin) they still point at
// one, so the slot's card is waited for, whichever it is.
bool NanoMenu::emuCardWaiting() const {
    char mode[PROPERTY_VALUE_MAX] = {}, id[PROPERTY_VALUE_MAX] = {};
    property_get(kEmuSdProp, mode, "");
    property_get(kEmuSdCardProp, id, "");
    const std::string card = emusync::cardKeyId(id);
    bool expected = mode[0] == '1' && !card.empty() && card.find('/') == std::string::npos && card[0] != '.';
    bool ready = false;
    if (expected) {
        auto isDir = [](const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); };
        // Its emulator folder reachable on the card's own mount (the direct links point there) and
        // through /storage, or the card mounted without one (nothing on it to wait for). The raw
        // mount point exists, empty and root-only, while vold still checks the card: only a mount
        // there counts (review44 round 1: the links were dangling when the launch went ahead).
        const bool raw = sdRawMounted(card);
        ready = raw && (isDir("/storage/" + card + "/emulator_config")
                        || (isDir("/storage/" + card)
                            && !isDir(nanoplat::get().volumes->rawRoot(card) + "/emulator_config")));
        // Its own mount is there and /storage follows, or a card is on its way that may be this one;
        // else (no microSD card in, or only another one) there is nothing to wait for.
        if (!ready) expected = raw || sdSlotVolumeThere();
    } else if (mode[0] == '1' && card.empty()) {
        const std::string sd = sdCardRoot();
        ready = !sd.empty() && sdIsSlot(sd);
        // Mounted, it is no longer on its way, a moment before apps can reach it: a wait that began goes on.
        expected = ready || sdSlotVolumeThere() || mEmuCardWait.waiting();
    }
    const bool waits = mEmuCardWait.waits(expected, ready, (int64_t)uptimeMillis());
    if (!waits && mEmuCardWait.timedOut() && !mEmuCardWaitLogged) {
        mEmuCardWaitLogged = true;
        ALOGW("sdmove: the card %s did not mount in %lld s; launches go on", card.empty() ? "in the slot" : card.c_str(),
              (long long)(nanomovegate::kCardWaitMs / 1000));
    }
    return waits;
}

// A launch hit the look after a game's move: its progress shows, with what starts once it ends.
// Circle stops it there (scraperCancel: the card gets back what it had, and the look does not try
// again this boot); a queued launch then starts.
void NanoMenu::emuMoveWaitShow() {
    mShowLaunchBusy = false;   // the modal says it
    mLaunchPending = false;    // never the home's re-fire: it could land on another item
    mScrapeProgActive = true;
    mEmuWaitShown = true;
    if (!mOverlayMode || mLaunchQueued.pkg.empty()) {
        mEmuWaitNote = trDyn("Try again once the move ends.");
    } else if (mLaunchQueued.game) {
        mEmuWaitNote = trDyn("Your game starts once the move ends.");
    } else {
        char buf[256];
        snprintf(buf, sizeof(buf), trDyn("%s starts once the move ends."), actionAppLabel(mLaunchQueued.pkg).c_str());
        mEmuWaitNote = buf;
    }
    ALOGI("sdmove: a launch waits for the move after a game (%s)",
          mLaunchQueued.pkg.empty() ? "not queued" : mLaunchQueued.pkg.c_str());
    mDisplayDirty = true;
}

// Every frame: the look after a game's move watched for a slow card (a launch waiting 30 s with
// nothing moved, or the move past 2 minutes: shown, so Circle can stop it), its progress closed once
// it ended (what it did is in the log), and a queued overlay launch started once nothing holds it.
void NanoMenu::emuMoveWaitTick() {
    const int64_t now = (int64_t)uptimeMillis();
    if (emuQuietMoveRunning()) {
        uint64_t done, total;
        {
            std::lock_guard<std::mutex> lk(mScrapeMutex);
            done = mScrapeBytesDone; total = mScrapeBytesTotal;
        }
        mEmuMoveWatch.progress(done, now);
        if (mEmuMoveWatch.slow(mEmuWaitShown, now)) {
            if (!mEmuWaitShown) {
                mScrapeProgActive = true;
                mEmuWaitShown = true;
            }
            char buf[256];
            snprintf(buf, sizeof(buf), trDyn("The microSD card is slow: %s of %s moved."),
                     nanofilejob::sizeText(done).c_str(), nanofilejob::sizeText(total).c_str());
            if (mEmuSlowNote != buf) {
                if (mEmuSlowNote.empty())
                    ALOGW("sdmove: the move after a game is slow: %llu of %llu bytes", (unsigned long long)done,
                          (unsigned long long)total);
                mEmuSlowNote = buf;
                mDisplayDirty = true;
            }
        }
    } else {
        mEmuMoveWatch.stop();
        if (mEmuWaitShown && mFileJobKind == 0) {
            mEmuWaitShown = false;
            mScrapeProgActive = false;
            mEmuWaitNote.clear();
            mEmuSlowNote.clear();
            mDisplayDirty = true;
        }
    }
    if (mLaunchQueued.pkg.empty()) return;
    if (!mOverlayMode) { mLaunchQueued = QueuedLaunch(); return; }
    if (mEmuWaitShown || biosWorkerBusy() || overlayLaunchWaits(mLaunchQueued.pkg, mLaunchQueued.game)) return;
    const QueuedLaunch q = mLaunchQueued;
    mLaunchQueued = QueuedLaunch();
    mShowLaunchBusy = false;
    ALOGI("overlay: %s starts now (it waited for emulator files)", q.pkg.c_str());
    overlayLaunchCommand(q.pkg, q.cmd, q.game, q.arcadeCore, q.arcadeRom, q.discIndex, q.keys);
}

// A move of emulator files running in this Nano or the other (it holds kEmuMoveLock).
bool emuMoveRunning() {
    const int fd = open(kEmuMoveLock, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool held = flock(fd, LOCK_SH | LOCK_NB) != 0;
    close(fd);
    return held;
}

// The microSD card emulator files are kept on: the slot's ("" none, or only a USB drive).
std::string NanoMenu::emuSdSlotCard() {
    const std::string card = sdCardRoot();
    return !card.empty() && sdIsSlot(card) ? card : std::string();
}

// Before a game or app starts: its settings as the card has them (the card adopted), then its own
// hotkey rules (NanoHotkeys.h provisionBeforeLaunch), so a first game after an install or a Clear
// Data has its hotkeys, then the DS/3DS screen profile (NanoDsLayoutApply.h, dslayout53) over them,
// so the next sync takes Nano's layout to the card rather than an old card copy undoing it. The
// hotkey rules come before the profile: after an install or a Clear Data they make the files the
// profile needs to find (WatermelonDS's preferences and files folder, SeedlessDS's shared_prefs),
// so the first game has its screen layout too (Dual Screen included). Both edit their own keys of the
// files they share (WatermelonDS's preferences, SeedlessDS's seedless_config.xml), one after the
// other, each under the provisioning lock (SeedlessDS's rules once more when the profile moved its
// screens or put them back: its L3 and R3 depend on it). A kept app may still be running (a process list can miss
// one named otherwise): its hotkey files are left to the background run. Every launch path of both
// homes calls this; an app opened on a screen of its own comes here through startAppOnScreen (beside):
// it starts no game, so the profile takes none (the launched game is the other screen's), and one that
// runs already is only brought there, so it is not stopped for what the card has.
void NanoMenu::emuSettingsSyncLaunch(const std::string& pkg, bool beside) {
    if (pkg.empty()) return;
    const bool kept = backgroundHas(pkg);   // before the waits: the home may be gone after them (panelLaunch)
    // owner54-7: not while Nano is installing this app's image build (pm freezes it; the launch would fail).
    nanoseam::apps::waitWhileAppRefreshes(pkg);
    const std::string card = emuSdMode() ? emuSdSlotCard() : std::string();
    if (!card.empty() && !(beside && sdPkgRunning(pkg))) {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(kEmuSdCardProp, v, "");
        std::string cardKey;
        sdCardKey(card, true, &cardKey);
        if (emusync::sameCard(cardKey, v)) emuSettingsSync(card, pkg, true, false);
    }
    nanohotkeys::provisionBeforeLaunch(pkg, kept);
    nanodsl::beforeLaunch(pkg, !beside);
}

// The one start of an app on a screen of its own, past overlayLaunchCommand and the home's hand-off: the
// Control Center's three (ccLaunchBottomApp) and the second screen's (panelLaunch). What every launch does
// first (emuSettingsSyncLaunch), then the start; stopPkg, the app it replaces, stops only then, so its
// screen is empty no longer than before. display < 0: the default display (a dual-stack app). wanted, when
// given, is asked once, right before the start: false starts nothing. On a worker thread only: this can take
// seconds. Nothing of the menu's is used after the preparation but what wanted uses.
void NanoMenu::startAppOnScreen(const std::string& stopPkg, const std::string& pkg, int display,
                                const std::function<bool()>& wanted) {
    nanoThreadNormalPriority();   // not the render thread's real-time priority, nor its children's
    emuSettingsSyncLaunch(pkg, true);
    // Thimsy's Wii Remote layouts too, as the overlay's launch of Dolphin by itself has them.
    if (pkg == kDolphinPkg && !sdPkgRunning(pkg)) nanohotkeys::dolphinWiiBeforeLaunch();
    if (wanted && !wanted()) {
        ALOGI("NanoMenu: %s is not started from here: closed, replaced or started meanwhile", pkg.c_str());
        return;
    }
    if (display < 0) nanoseam::apps::launchReplacing(stopPkg, pkg);
    else nanoseam::apps::launchOnDisplay(stopPkg, pkg, display);
}

bool NanoMenu::panelStartWanted(uint32_t gen) const {
    return mPanelAppGen.load(std::memory_order_acquire) == gen &&
           mPanelAppGoneGen.load(std::memory_order_acquire) != gen;
}

// The home leaves for a game while the second screen's app is still being made ready (a lock can hold that
// for seconds): the app starts now, as it is, or it would end with this process, never started. Its worker
// starts nothing then. The token: ~NanoMenu waits a moment, so the start is on its way before the process ends.
void NanoMenu::firePanelStart() {
    const std::shared_ptr<PanelStart> start = std::move(mPanelStart);
    mPanelStart.reset();
    if (!start || !start->held.exchange(false) || !panelStartWanted(start->gen)) return;
    ALOGI("NanoMenu: %s starts on the second screen now, the home is leaving", start->pkg.c_str());
    std::thread([start, running = mWorkerExit.enter()] {
        nanoThreadNormalPriority();
        nanoseam::apps::launchOnDisplay("", start->pkg, start->display);
    }).detach();
}

// A card new to this device (never synced here) that has emulator files while this device kept its
// own with another card: whose settings win is asked (emuSdForeignDialog). cardKey: the card by its
// id and serial, so another card of the same id is a new one.
static bool emuSdForeign(const std::string& card, const std::string& cardKey) {
    struct stat st;
    if (stat((card + "/emulator_config").c_str(), &st) != 0 || !S_ISDIR(st.st_mode)
        || !sdHasFiles(card + "/emulator_config", {}))
        return false;
    std::string text;
    sdReadFile(kEmuSyncBase, &text);
    const emusync::Seen seen = emusync::cardSeen(emusync::baseLoad(text), cardKey);
    if (seen == emusync::Seen::This) return false;
    if (seen == emusync::Seen::None) {
        // Never synced here (or its record is lost): a reinstall (its emulators' settings still empty)
        // takes the card's; a device that has been used asks.
        for (const auto& it : emusync::items()) {
            if (it.many) continue;   // RetroArch's profiles: mostly what it unpacked itself
            std::set<std::string> rels;
            sdSyncList(emusync::appPath(it), std::string(), it.skip, &rels);
            struct stat fst;
            if (!rels.empty() || (lstat(emusync::appPath(it).c_str(), &fst) == 0 && S_ISREG(fst.st_mode))) return true;
        }
        return false;
    }
    return true;
}

void NanoMenu::emuSdForeignDialog() {
    mPs3DlgOptions.clear(); mPs3DlgSwatch.clear();
    mPs3DlgSlider = false; mPs3DlgKind = 0; mPs3DlgType = 1; mPs3DlgThemeKey = 67; mPs3DlgBinding = nullptr;
    mPs3DlgIllust = 0; mPs3DlgNotice.clear(); mPs3DlgRomInfo = false; mPs3DlgAppInfo = false;
    mPs3DlgTitle = "This microSD Card Has Emulator Files";
    mPs3DlgBody = trDyn("It has emulator settings and saves from another device or an older copy. Use the card's in "
                        "place of this device's, or keep this device's and copy them to the card?");
    mPs3DlgOptions.push_back("Not Now");            mPs3DlgSwatch.push_back(-1);
    mPs3DlgOptions.push_back("Use the Card's");     mPs3DlgSwatch.push_back(-1);
    mPs3DlgOptions.push_back("Keep This Device's"); mPs3DlgSwatch.push_back(-1);
    mPs3DlgSel = 0; mPs3DlgOrigSel = 0;
    mPs3DlgIconTex = 0; mPs3DlgIconNmap = nmapForIcon(62);
    mPs3DlgIconR = mPs3DlgIconG = mPs3DlgIconB = 1.0f;
    mPs3DlgActive = true; mPs3DlgAnim = 0.0f; mPs3DlgClosing = false; mPs3DlgBlurValid = false;
    mEmuSdAsking = true;
}

// The card question (theme key 67): 0 Not Now (this boot), 1 Use the Card's, 2 Keep This Device's.
void NanoMenu::emuSdForeignChoice(int sel) {
    mEmuSdAsking = false;
    const std::string card = emuSdSlotCard();
    if (card.empty() || card != mEmuSdCard) return;   // taken out meanwhile: asked again when it is back
    std::string cardKey;
    if (!sdCardKey(card, false, &cardKey) || cardKey != mEmuSdKey) { mEmuSdCard.clear(); return; }   // so too with another card in
    if (sel != 1 && sel != 2) {
        property_set(kEmuSdSkipProp, cardKey.c_str());
        return;
    }
    if (biosWorkerBusy()) { mEmuSdCard.clear(); return; }   // its settings are being written: asked again after
    if (sel == 1) property_set(kEmuSdAppWinsProp, "");   // the choice made now, not one held from before
    emuSdAdoptBegin(card, sel == 2);
}

// An adoption's (or setup's) move ended, or found nothing to do: the card counts as adopted (kept in
// step from now on) when it went through; else it is not adopted again this boot.
void NanoMenu::emuSdAdoptDone(bool ok) {
    if (mEmuSdAdoptingId.empty()) return;
    property_set(ok ? kEmuSdCardProp : kEmuSdAdoptFailedProp, mEmuSdAdoptingId.c_str());
    mEmuSdAdoptingId.clear();
}

// Adopting a card: what names a card that is out points at it, its settings are synced, then the
// move points the emulators at it. Launches wait while that runs (emuSdAdopting).
void NanoMenu::emuSdAdoptBegin(const std::string& card, bool appWins) {
    if (mEmuSdLockFd < 0) {   // one Nano process adopts a card (two would start two moves)
        const int fd = open("/data/system/nano_emu_sd.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (fd < 0) return;
        if (flock(fd, LOCK_EX | LOCK_NB) != 0) { close(fd); mEmuSdCard.clear(); return; }   // tried again
        mEmuSdLockFd = fd;
    }
    // Keep This Device's, chosen for this card before an adoption that didn't finish, still holds.
    std::string cardKey;
    sdCardKey(card, false, &cardKey);   // read before it was asked about
    char held[PROPERTY_VALUE_MAX] = {}, adopted[PROPERTY_VALUE_MAX] = {};
    property_get(kEmuSdAppWinsProp, held, "");
    appWins = appWins || emusync::sameCard(cardKey, held);
    // The card adopted before has this one's id and gives way now: its records go with this one's sync, so
    // it is asked about when it comes back, also when this adoption does not finish.
    property_get(kEmuSdCardProp, adopted, "");
    if (emusync::cardKeyId(adopted) == emusync::cardKeyId(cardKey) && !emusync::sameCard(cardKey, adopted))
        property_set(kEmuSdCardProp, "");
    mEmuSdAdoptPending = true;
    mEmuSdAdoptCard = card;
    mEmuSdAppWins = appWins;
    mEmuSdAdoptSynced = false;
    property_set(kEmuSdAppWinsProp, appWins ? cardKey.c_str() : "");
    emuSettingsSyncAsync(card, appWins, true);
}

bool NanoMenu::emuSdAdopting() const {
    if (mFileJobKind == 4 && (mSdMoveAdopt || !mEmuSdAdoptingId.empty())) return true;
    if (!mEmuSdAdoptPending) return false;
    if (mEmuSyncRunning.load() > 0) return true;
    return !mEmuSdAdoptStalled && !property_get_bool("sys.gammaos.nano.app_launched", false);   // as emuSdTick
}

// At the home screen: a card new to this device is adopted, its settings first; the card adopted
// before is kept in step, every 10 s, and looked at again after each game for emulators that ran
// for the first time. The syncs run on a thread of their own.
void NanoMenu::emuSdTick() {
    // Not over setup's pages (its move's lines are its own) or a game: said once back at the home.
    if (sAzaharPointFailed.load() && !mSetupWizardActive && !property_get_bool("sys.gammaos.nano.app_launched", false)
        && sAzaharPointFailed.exchange(false))
        photoShowBanner(trDyn("Azahar's folder could not be set to internal storage. It stays on the microSD card."));
    const int64_t now = elapsedRealtime();
    if (now - mEmuSdCheckMs < 3000 && !mEmuSyncDone.exchange(false)) return;
    mEmuSdCheckMs = now;
    if (mEmuSdLockFd >= 0 && !mEmuSdAdoptPending && !emuSdAdopting()) { close(mEmuSdLockFd); mEmuSdLockFd = -1; }
    // The card question closed without an answer (Home held, another dialog over it): asked again.
    if (mEmuSdAsking && !(mPs3DlgActive && mPs3DlgThemeKey == 67)) { mEmuSdAsking = false; mEmuSdCard.clear(); }
    if (property_get_bool("sys.gammaos.nano.app_launched", false)) {
        mEmuSdRecheck = true;
        mLaunchHandOffMs = 0;   // handed off
        return;
    }
    if (const int64_t h = mLaunchHandOffMs.load(); h != 0 && now - h < 30000) return;
    if (mFileJobKind != 0 || mEmuSyncRunning.load() > 0) return;
    // Held up by other work: an adoption waiting on it lets games start meanwhile.
    mEmuSdAdoptStalled = mSetupWizardActive || sdAutoDeleting() || !mScrapeMoveDst.empty() || biosWorkerBusy()
                         || !property_get_bool("sys.boot_completed", false);
    { std::lock_guard<std::mutex> lk(mScrapeMutex); mEmuSdAdoptStalled = mEmuSdAdoptStalled || mScrapeRunning; }
    if (mEmuSdAdoptStalled) return;
    if (esdeSdTick()) return;   // Keep ES-DE on the microSD card first: its move runs alone
    if (!emuSdMode()) {   // turned off: a card is adopted again once it is turned on
        if (!mEmuSdCard.empty()) {
            property_set(kEmuSdCardProp, "");
            property_set(kEmuSdSkipProp, "");
            property_set(kEmuSdAppWinsProp, "");
        }
        mEmuSdCard.clear();
        mEmuSdAdoptPending = false;
        return;
    }
    const std::string card = emuSdSlotCard();   // a USB drive is never adopted
    std::string cardKey;
    if (!card.empty() && !sdCardKey(card, false, &cardKey)) {
        // Just mounted: which card it is, read off this thread, then looked at at once.
        mEmuSyncRunning++;
        std::thread([this, card, running = mWorkerExit.enter(), quit = mWorkerExit.quitAsker()]() {
            nanoThreadNormalPriority();
            std::string key;
            sdCardKey(card, true, &key);
            if (quit()) return;   // the menu may be gone
            mEmuSyncRunning--;
            mEmuSyncDone = true;
        }).detach();
        return;
    }
    const bool cardIn = card != mEmuSdCard || cardKey != mEmuSdKey;   // came in, or another one at the same path
    if (cardIn) mEmuSdAdoptPending = false;   // the card being adopted went
    if (card.empty()) {
        // An adoption that failed is tried again when a card comes in (or at the next start).
        if (!mEmuSdCard.empty()) property_set(kEmuSdAdoptFailedProp, "");
        mEmuSdCard.clear();
        return;
    }
    char adopted[PROPERTY_VALUE_MAX] = {}, skipped[PROPERTY_VALUE_MAX] = {}, failed[PROPERTY_VALUE_MAX] = {};
    property_get(kEmuSdCardProp, adopted, "");
    property_get(kEmuSdSkipProp, skipped, "");
    property_get(kEmuSdAdoptFailedProp, failed, "");
    if (cardIn) {
        if (mPs3DlgActive) return;   // asked once the dialog open is closed
        mEmuSdCard = card;
        mEmuSdKey = cardKey;
        mEmuSdSyncMs = now;
        const emusync::CardStep step = emusync::cardStep(cardKey, adopted, skipped, failed);
        if (step == emusync::CardStep::Leave) return;
        if (step == emusync::CardStep::Keep) {   // the card adopted before: kept in step, nothing waits for it
            emuSettingsSyncAsync(card);
            mEmuSdRecheck = true;
            return;
        }
        if (emuSdForeign(card, cardKey)) { emuSdForeignDialog(); return; }
        emuSdAdoptBegin(card, false);
        return;
    }
    // Not under a dialog: the clashes one asks about need the move's state as it left it.
    if (mPs3DlgActive) return;
    if (mEmuSdAdoptPending && card == mEmuSdAdoptCard) {
        if (!mEmuSdAdoptSynced) {   // its sync stopped early (the other Nano's move): run again
            if (now - mEmuSdSyncMs >= 3000) {
                mEmuSdSyncMs = now;
                emuSettingsSyncAsync(card, mEmuSdAppWins, true);
            }
            return;
        }
        // Points every emulator at the card (its folders there, else its files moved there), as
        // setup does; nothing to do says nothing. Keeping this device's files is a move as from the
        // menu: the clashes are asked about.
        mSdMoveRoot = card;
        mSdMoveAuto = !mEmuSdAppWins;
        mSdMoveAdopt = !mEmuSdAppWins;
        mEmuSdAdoptingId = cardKey;
        emuMoveStart();
        if (mFileJobKind == 4 || !mEmuMoveBusy) {   // started, or nothing to do; else tried again
            mEmuSdAdoptPending = false;
            mEmuSdAppWins = false;
        }
        if (mFileJobKind == 4) {
            mLaunchPending = false;   // its progress is on screen; the game is started again after
        } else {
            mSdMoveAuto = false;
            mSdMoveAdopt = false;
            if (mEmuMoveBusy) mEmuSdAdoptingId.clear();
            else emuSdAdoptDone(!mEmuMoveRefused);   // nothing to move: adopted as it is
        }
        return;
    }
    if (!emusync::sameCard(cardKey, adopted)) {
        // No card is adopted any more (its sync found another card's records under the name): looked at anew.
        if (!adopted[0] && !emusync::sameCard(cardKey, skipped) && !emusync::sameCard(cardKey, failed)) mEmuSdCard.clear();
        return;
    }
    char failedGroups[PROPERTY_VALUE_MAX] = {};
    property_get(kEmuSdFailedProp, failedGroups, "");
    if (mEmuSdRecheck && strcmp(failedGroups, "all") != 0) {
        // After a game (or in a Nano started since): an emulator that ran for the first time made
        // its settings and files on internal storage; they move to the card and it is pointed there.
        // Nothing to do says nothing and stops nothing; launches only wait for a move.
        mEmuSdRecheck = false;
        mSdMoveRoot = card;
        mSdMoveAuto = mSdMoveAdopt = mSdMoveQuiet = true;
        emuMoveStart();
        mSdMoveQuiet = false;
        if (mFileJobKind != 4) {
            mSdMoveAuto = false;
            mSdMoveAdopt = false;
            mEmuSdRecheck = mEmuMoveBusy;   // another move or a sync: looked at again
            if (mEmuMoveRefused) property_set(kEmuSdFailedProp, "all");
        }
        return;
    }
    if (now - mEmuSdSyncMs < 10000) return;
    mEmuSdSyncMs = now;
    emuSettingsSyncAsync(card);
}

// The settings files the move rewrites by full path, besides the emulators' own settings: Flycast's
// emu.cfg and ARMSX2's inis, on the card (emuMoveStart's mSdMoveEmuDirs).
static const char* const kFlycastCfgFiles[] = {"/emu.cfg"};
static const char* const kArmsx2IniFiles[] = {"/PCSX2-Android.ini", "/inis/PCSX2.ini"};

static std::string sdEmuDir(const std::map<std::string, std::string>& dirs, const char* key) {
    auto it = dirs.find(key);
    return it == dirs.end() ? std::string() : it->second;
}

// Flycast's emu.cfg names folders by full path once one is chosen in its settings: the ones in what moved.
// false: one of its files could not be changed.
static bool sdFlycastCfgFollow(const std::map<std::string, std::string>& dirs) {
    const std::string from = sdEmuDir(dirs, "flycast-from"), to = sdEmuDir(dirs, "flycast");
    if (from.empty() || to.empty()) return true;
    bool ok = true;
    std::vector<std::pair<std::string, std::string>> map;
    if (!sdEmuDir(dirs, "flycast-own").empty()) map.push_back({from, to});
    else for (const char* part : {"/data", "/mappings", "/textures"}) map.push_back({from + part, to + part});
    for (const char* f : kFlycastCfgFiles) {
        const int err = nanora::raEditFile(to + f, [&](std::string* t) {
            const std::string n = flycastRewriteCfg(*t, map);
            if (n == *t) return false;
            *t = n;
            return true;
        });
        if (err && err != ENOENT) { ALOGW("sdmove: Flycast's %s: %s", f + 1, strerror(err)); ok = false; }
    }
    return ok;
}

// ARMSX2's settings name a folder by full path only when one was chosen; the BIOS stays in its app
// folder (ARMSX2 sets that path itself when it starts).
// From ARMSX2's own folder on the card ("armsx2-twin") its resources came along, so they follow too, and
// armsx2-settings.json (which may name folders by full path) follows with the inis.
// false: one of its files could not be changed.
static bool sdArmsx2IniFollow(const std::map<std::string, std::string>& dirs) {
    const std::string from = sdEmuDir(dirs, "armsx2-from"), to = sdEmuDir(dirs, "armsx2");
    if (from.empty() || to.empty()) return true;
    bool ok = true;
    const bool twin = !sdEmuDir(dirs, "armsx2-twin").empty();
    const std::string bios = std::string(appdef::kArmsx2DefDir) + "/bios";
    for (const char* ini : kArmsx2IniFiles) {
        const int err = nanora::raEditFile(to + ini, [&](std::string* t) {
            const std::string n = armsx2RewriteIni(*t, from, to, bios, twin);
            if (n == *t) return false;
            *t = n;
            return true;
        });
        if (err && err != ENOENT) { ALOGW("sdmove: ARMSX2's %s: %s", ini + 1, strerror(err)); ok = false; }
    }
    if (!twin) return ok;
    const int err = nanora::raEditFile(to + "/armsx2-settings.json", [&](std::string* t) {
        const std::string n = armsx2RewriteJson(*t, from, to);
        if (n == *t) return false;
        *t = n;
        return true;
    });
    if (err && err != ENOENT) { ALOGW("sdmove: ARMSX2's armsx2-settings.json: %s", strerror(err)); ok = false; }
    return ok;
}

// This device's part of its moves' markers' names (nanofilejob::Mark): random, made once and kept, so a
// card that comes from another device (or from this one before a reset) is known by it. "" when it can
// not be kept.
static std::string sdMoveDeviceId() {
    const std::string path = std::string(kEmuMoveLock) + ".id";   // beside the moves' lock, on internal storage
    auto valid = [](const std::string& s) { return s.size() == 16 && s.find_first_not_of("0123456789abcdef") == std::string::npos; };
    std::string id;
    int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd >= 0) {
        char buf[17];
        const ssize_t n = read(fd, buf, sizeof(buf));
        close(fd);
        if (n > 0) id.assign(buf, (size_t)n);
        if (valid(id)) return id;
    }
    unsigned char raw[8];
    fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    const bool got = fd >= 0 && read(fd, raw, sizeof(raw)) == (ssize_t)sizeof(raw);
    if (fd >= 0) close(fd);
    id.clear();
    for (size_t i = 0; got && i < sizeof(raw); i++) {
        char hex[3];
        snprintf(hex, sizeof(hex), "%02x", raw[i]);
        id += hex;
    }
    // Kept before a marker names it: a marker of a lost id would be another device's.
    if (got && atomicfile::writeFile(path, id, 0600, atomicfile::Sync::Folder)) return id;
    ALOGW("sdmove: no device id could be kept: %s", strerror(errno));
    return std::string();
}

// One each: the other Nano may run the other move meanwhile.
nanofilejob::Mark sdMoveMark(const std::string& card, bool esde) {
    return {card, esde ? ".thimsy-move-es-de" : ".thimsy-move-emulators", sdMoveDeviceId()};
}

// The files on the card that fileJobRelocate changes, by the names it changes them under.
bool NanoMenu::fileJobRewrites(int group, const std::string& dst) const {
    if (mFileJobKind != 4 && mFileJobKind != 5) return false;
    auto oneOf = [&](const char* key, const auto& files) {
        const std::string dir = sdEmuDir(mSdMoveEmuDirs, key);
        return !dir.empty() && std::any_of(std::begin(files), std::end(files), [&](const char* f) { return dst == dir + f; });
    };
    if (group == kGroupFlycast) return oneOf("flycast", kFlycastCfgFiles);
    if (group == kGroupArmsx2)
        return oneOf("armsx2", kArmsx2IniFiles) || dst == sdEmuDir(mSdMoveEmuDirs, "armsx2") + "/armsx2-settings.json";
    return group == kGroupRetroArch && !mFileJobTo.empty()
           && (dst == mFileJobTo + "/retroarch.cfg" || sdUnder(dst, nanora::raPart(mFileJobTo, "config"))
               || sdUnder(dst, nanora::raPart(mFileJobTo, "playlists")));
}

// Worker thread, a Move ES-DE that was cancelled or failed: the card's files that the merged copies replaced
// are put back, each on the card for good before the only other copy goes (a slow card takes its time over
// that). (Most were never replaced.) step: after each one.
void esdeCardOrigBack(const std::string& card, const std::function<void()>& step) {
    std::vector<std::string> files;
    sdListFiles(kEsdeCardOrig, std::string(), &files);
    bool restored = true;
    for (const auto& f : files) {
        std::string text, there;
        const std::string to = card + "/" + f;
        restored = sdReadFile(std::string(kEsdeCardOrig) + "/" + f, &text)
                   && ((sdReadFile(to, &there) && there == text) || sdWriteFile(to, text, atomicfile::Sync::Folder))
                   && restored;
        step();
    }
    if (restored) sdRemoveTree(kEsdeCardOrig);
    else ALOGW("sdmove: some of the card's ES-DE files could not be put back; they are in %s", kEsdeCardOrig);
}

// Worker thread, after a clean copy: points a group's emulator at its folder on the card.
bool NanoMenu::fileJobRelocate(int group) {
    if (mFileJobKind == 3 && group == kGroupEsde) {
        // Nano on the card before an original goes: a crash after this finds it there.
        property_set("persist.gammaos.nano.esde.mediadir", "");
        property_set("persist.gammaos.scraper.dir", (mSdMoveCard + "/nano").c_str());
        property_set("persist.gammaos.nano.esde.dir", mSdMoveCard.c_str());
        return true;
    }
    if (mFileJobKind == 5) {   // Overwrite on SD Card: the restored settings files name the internal folders
        if (group == kGroupRetroArch) return retroarchFolderRewrite();
        if (group == kGroupFlycast) return sdFlycastCfgFollow(mSdMoveEmuDirs);
        if (group == kGroupArmsx2) return sdArmsx2IniFollow(mSdMoveEmuDirs);
        return true;
    }
    if (mFileJobKind != 4) return true;
    switch (group) {
        case kGroupRetroArch:
            if (!retroarchFolderRewrite()) return false;
            property_set("persist.gammaos.retroarch.dir", mFileJobTo.c_str());
            retroarchConfigFile();   // published for the next home-screen launch
            nanoseam::apps::allowAllFilesAccess("com.retroarch.aarch64");
            return true;
        case kGroupPpsspp: {
            auto it = mSdMoveEmuDirs.find("ppsspp");
            if (it == mSdMoveEmuDirs.end()) return true;
            sdStopIfRunning("org.ppsspp.ppsspp");
            sdMkdirs(it->second + "/PSP");   // PPSSPP asks for a folder again when it is not there
            if (!sdWriteAppFile(kPpssppMemstickFile, it->second)) {
                ALOGW("sdmove: PPSSPP's memory stick setting could not be written");
                return false;
            }
            nanoseam::apps::allowAllFilesAccess("org.ppsspp.ppsspp");
            return true;
        }
        case kGroupFlycast: {
            auto it = mSdMoveEmuDirs.find("flycast");
            if (it == mSdMoveEmuDirs.end()) return true;
            sdStopIfRunning("com.flycast.emulator");
            sdMkdirs(it->second);
            // Its files on the card first: Flycast is not pointed at settings that still name the old folders.
            std::string prefs;
            if (!sdFlycastCfgFollow(mSdMoveEmuDirs) || !sdPrefsToEdit(kFlycastPrefs, &prefs)) return false;
            if (!sdPrefsSet(&prefs, "home_directory", it->second + "/") || !sdWriteAppFile(kFlycastPrefs, prefs)) return false;
            nanoseam::apps::allowAllFilesAccess("com.flycast.emulator");
            return true;
        }
        // M64Plus FZ reaches the card through GammaOS's MediaProvider, which lets every app use any
        // folder by its path; it is pointed at a plain folder, not one picked through Android.
        case kGroupMupen: {
            auto it = mSdMoveEmuDirs.find("m64plus");
            if (it == mSdMoveEmuDirs.end()) return true;
            sdStopIfRunning("org.mupen64plusae.v3.fzurita");
            sdMkdirs(it->second + "/GameData");
            std::string prefs;
            if (!sdPrefsToEdit(kMupenPrefs, &prefs)) return false;
            return sdPrefsSet(&prefs, "gameDataStorageType", "external")
                   && sdPrefsSet(&prefs, "gameDataStoragePath", sdFileUri(it->second))
                   && sdWriteAppFile(kMupenPrefs, prefs);
        }
        case kGroupArmsx2: {
            auto it = mSdMoveEmuDirs.find("armsx2");
            if (it == mSdMoveEmuDirs.end()) return true;
            sdStopIfRunning("com.armsx2");
            sdMkdirs(it->second);
            // Its files on the card first, as Flycast's.
            std::string prefs;
            if (!sdArmsx2IniFollow(mSdMoveEmuDirs) || !sdPrefsToEdit(kArmsx2Prefs, &prefs)) return false;
            if (!sdPrefsSet(&prefs, "systemDir", it->second) || !sdWriteAppFile(kArmsx2Prefs, prefs)) return false;
            if (!sdEmuDir(mSdMoveEmuDirs, "armsx2-twin").empty())
                ALOGI("sdmove: ARMSX2 now uses %s; its old folder %s on the card was kept (delete it when sure)",
                      it->second.c_str(), sdEmuDir(mSdMoveEmuDirs, "armsx2-from").c_str());
            return true;
        }
        case kGroupScummvm: {
            auto it = mSdMoveEmuDirs.find("scummvm");
            if (it == mSdMoveEmuDirs.end()) return true;
            sdStopIfRunning("org.scummvm.scummvm");
            sdMkdirs(it->second);
            std::string ini;
            if (!nanobios::appFileRead(kScummvmIni, &ini)) return false;
            return sdWriteAppFile(kScummvmIni, scummvmSetSavePath(ini, mSdMoveEmuDirs["scummvm-from"], it->second));
        }
        case kGroupVita3k: {   // the copy of its folder on internal storage takes its place, and it is pointed there
            auto it = mSdMoveEmuDirs.find("vita3k");
            if (it == mSdMoveEmuDirs.end()) return true;
            sdStopIfRunning("org.vita3k.emulator");
            const std::string dest = rawStoragePath(it->second);
            struct stat ps;
            if (lstat(dest.substr(0, dest.find_last_of('/')).c_str(), &ps) != 0) return false;
            struct stat cs;
            const std::string copy = dest + kBackCopy;
            const bool hadCopy = lstat(copy.c_str(), &cs) == 0;
            if (!sdPutCopyInPlace(sdEmuDir(mSdMoveEmuDirs, "vita3k-from"), dest, ps.st_uid, ps.st_gid)) return false;
            if (sdVita3kPointAt(it->second)) return true;
            // Not pointed: the copy goes back to its .nano-new name, where the failed group's files are
            // removed (left in place it would be an orphan that every later try finds in the way).
            if (hadCopy) rename(dest.c_str(), copy.c_str());
            return false;
        }
        case kGroupAzahar: {   // each folder's copy takes its place; Azahar is given the folder as if picked, as before
            auto it = mSdMoveEmuDirs.find("azahar");
            if (it == mSdMoveEmuDirs.end()) return true;
            sdStopIfRunning("org.azahar_emu.azahar");
            const std::string dest = rawStoragePath(it->second);
            struct stat ps, own;
            if (lstat(dest.substr(0, dest.find_last_of('/')).c_str(), &ps) != 0) return false;
            // The folder itself (made for the copies when it was not there) belongs to the storage's owner.
            if (lstat(dest.c_str(), &own) == 0 && (own.st_uid != ps.st_uid || own.st_gid != ps.st_gid))
                lchown(dest.c_str(), ps.st_uid, ps.st_gid);
            const std::string from = sdEmuDir(mSdMoveEmuDirs, "azahar-from");
            const auto parts = azaharMoveParts(from, dest);   // the card's own spelling of each name
            // All or none: every part is checked before any is renamed, and one that fails to rename
            // puts the earlier ones back, so a failed try leaves only the copies (the next try removes them).
            for (const auto& part : parts)
                if (!sdCopyReady(part.first, part.second)) return false;
            // The grant (which can wait many seconds) before the renames, so only the settings write is
            // left between them and Azahar using the folder: a stop there leaves no copy in place that
            // Azahar does not use, which the next try would find in the way and copy around again.
            if (!sdAzaharGrantAt(it->second)) return false;
            std::vector<std::pair<std::string, std::string>> done;   // dest, its copy
            for (const auto& part : parts) {
                struct stat cs;
                const std::string copy = part.second + kBackCopy;
                const bool hadCopy = lstat(copy.c_str(), &cs) == 0;
                if (!sdPutCopyInPlace(part.first, part.second, ps.st_uid, ps.st_gid, true)) {
                    for (const auto& d : done) rename(d.first.c_str(), d.second.c_str());
                    return false;
                }
                if (hadCopy) done.emplace_back(part.second, copy);
            }
            if (sdAzaharSetDir(it->second)) return true;
            // Not pointed: the copies go back to their .nano-new names too, where the failed group's
            // files are removed (left in place they would be orphans in the way of every later try).
            for (const auto& d : done) rename(d.first.c_str(), d.second.c_str());
            return false;
        }
        case kGroupSeedless: {   // a folder of its own only as one picked through Android, like Azahar
            auto it = mSdMoveEmuDirs.find("seedlessds");
            if (it == mSdMoveEmuDirs.end()) return true;
            sdStopIfRunning("com.seedlessds.app");
            sdMkdirs(it->second);
            const std::string volume = mSdMoveRoot.substr(mSdMoveRoot.find_last_of('/') + 1);
            if (!sdUriGrant(kSeedlessPkg, volume, "emulator_config/seedlessds")) return false;
            std::string prefs;
            if (!sdPrefsToEdit(kSeedlessPrefs, &prefs)) return false;
            return sdPrefsSetInt(&prefs, "_SaveLocation", kSeedlessSaveFolder)
                   && sdPrefsSet(&prefs, "_SaveFolder", azaharTreeUri(volume, "emulator_config/seedlessds"))
                   && sdWriteAppFile(kSeedlessPrefs, prefs);
        }
        case kGroupHakux:   // its hard disk copy takes its place (hakuxhdd-2); the links of the rest follow
            sdStopIfRunning(kHakuxPkg);
            return hakuxFinish();
    }
    return true;
}

// ---------------------------------------------------------------------------
// After a move: switch over, then the clashes.
// ---------------------------------------------------------------------------

// Move Emulator Files: the emulators left as they were, a line for each reason naming every one it
// applies to (so a 640x480 dialog holds them all), then those that keep their folder on the card
// where it is (withLeft).
// hakuxBack: the move copied hakuX's hard disk from the card into its folder (sdReturnGroup).
static std::vector<std::string> emuMoveSummary(const std::vector<nanofilejob::GroupProblem>& problems,
                                               const std::vector<int>& leftOnCard, bool withLeft, bool hakuxBack) {
    const int kLeftOnCard = 0;   // not a GroupWhy
    const int kBack = 100;       // kBack + a GroupWhy: a folder coming back to internal storage (Azahar, Vita3K, hakuX's disk) that did not
    struct Reason { int why; std::vector<std::string> names; uint64_t need, avail; };
    std::vector<Reason> reasons;   // in the order first met
    auto add = [&](int why, const std::string& name, uint64_t need, uint64_t avail) {
        auto it = std::find_if(reasons.begin(), reasons.end(), [&](const Reason& r) { return r.why == why; });
        if (it == reasons.end()) it = reasons.insert(reasons.end(), Reason{why, {}, need, avail});
        else it->avail = std::min(it->avail, avail);   // room is given in the job's order: the last left the least
        if (std::find(it->names.begin(), it->names.end(), name) == it->names.end())
            it->names.push_back(name);   // once
    };
    // The card filled up during the copy (kGroupCardFull): said once, first, and those emulators are
    // named with the ones whose files could not be copied.
    bool cardFull = false;
    for (const auto& p : problems) {
        cardFull = cardFull || p.why == nanofilejob::kGroupCardFull;
        add((p.why == nanofilejob::kGroupCardFull ? (int)nanofilejob::kGroupCopyFailed : p.why) + (sdReturnGroup(p.group, hakuxBack) ? kBack : 0),
            groupName(p.group), p.need, p.avail);
    }
    if (withLeft)
        for (int g : leftOnCard) add(kLeftOnCard, groupName(g), 0, 0);
    std::vector<std::string> lines;
    if (cardFull) lines.push_back(trDyn("The destination is full. The copy stopped."));
    for (const auto& r : reasons) {
        const bool one = r.names.size() == 1;
        std::string names;
        for (const auto& n : r.names) names += (names.empty() ? "" : ", ") + n;
        const std::string need = nanofilejob::sizeText(r.need), avail = nanofilejob::sizeText(r.avail);
        char msg[600];
        if (r.why > kBack) {   // their folders stay on the card as they were, in use there (internalonly-3)
            const int w = r.why - kBack;
            if (w == nanofilejob::kGroupNoRoom)
                snprintf(msg, sizeof(msg), one ? trDyn("%s was not brought back to internal storage: it needs %s and only %s is left. It stays on the microSD card.")
                                               : trDyn("%s were not brought back to internal storage: there is not enough room (%s needed, %s left). They stay on the microSD card."),
                         names.c_str(), need.c_str(), avail.c_str());
            else if (w == nanofilejob::kGroupNotSet)
                snprintf(msg, sizeof(msg), one ? trDyn("%s could not be set to use internal storage. It stays on the microSD card.")
                                               : trDyn("%s could not be set to use internal storage. They stay on the microSD card."),
                         names.c_str());
            else
                snprintf(msg, sizeof(msg), one ? trDyn("%s was not brought back to internal storage: some of its files could not be read or copied. It stays on the microSD card.")
                                               : trDyn("%s were not brought back to internal storage: some of their files could not be read or copied. They stay on the microSD card."),
                         names.c_str());
            lines.push_back(msg);
            continue;
        }
        if (r.why == nanofilejob::kGroupNoRoom && one)
            snprintf(msg, sizeof(msg), trDyn("%s was not moved: it needs %s and only %s is left on the microSD card."),
                     names.c_str(), need.c_str(), avail.c_str());
        else if (r.why == nanofilejob::kGroupNoRoom)
            snprintf(msg, sizeof(msg),
                     trDyn("%s were not moved: there is not enough room for them on the microSD card. Only %s is left."),
                     names.c_str(), avail.c_str());
        else if (r.why == nanofilejob::kGroupUnreadable)
            snprintf(msg, sizeof(msg), one ? trDyn("%s was not moved: some of its files could not be read.")
                                           : trDyn("%s were not moved: some of their files could not be read."),
                     names.c_str());
        else if (r.why == nanofilejob::kGroupCopyFailed)
            snprintf(msg, sizeof(msg), one ? trDyn("%s was not moved: some of its files could not be copied.")
                                           : trDyn("%s were not moved: some of their files could not be copied."),
                     names.c_str());
        else if (r.why == nanofilejob::kGroupMissing)
            snprintf(msg, sizeof(msg), one ? trDyn("%s was not moved: its folder was not found.")
                                           : trDyn("%s were not moved: their folders were not found."),
                     names.c_str());
        else if (r.why == kLeftOnCard)
            snprintf(msg, sizeof(msg), one ? trDyn("%s already uses a folder on the microSD card. It stays there.")
                                           : trDyn("%s already use folders on the microSD card. They stay there."),
                     names.c_str());
        else
            snprintf(msg, sizeof(msg), one ? trDyn("%s was not moved: it could not be set to use the microSD card.")
                                           : trDyn("%s were not moved: they could not be set to use the microSD card."),
                     names.c_str());
        lines.push_back(msg);
    }
    return lines;
}

static std::string sdJoinLines(const std::vector<std::string>& lines, const char* sep) {
    std::string text;
    for (const auto& l : lines) text += (text.empty() ? "" : sep) + l;
    return text;
}

// The card's copy of a clash is still there as it was kept: only then may its internal copy go.
static bool sdCardCopyThere(const nanofilejob::Conflict& c) {
    struct stat st;
    if (lstat(c.dst.c_str(), &st) != 0) return false;
    return c.dstSize < 0 || (S_ISREG(st.st_mode) && (int64_t)st.st_size == c.dstSize);
}

void NanoMenu::sdMoveFinish(int kind, bool cancelled, int failed) {
    struct AdoptEnd {   // a card adopted (emuSdTick): back to asking once this move is done
        NanoMenu* m;
        bool esde;
        ~AdoptEnd() {
            if (esde && m->mEsdeSdLockFd >= 0) { close(m->mEsdeSdLockFd); m->mEsdeSdLockFd = -1; }
            if (m->mSdMoveAdopt) { m->mSdMoveAdopt = false; m->mSdMoveAuto = false; }
            m->mSdMoveQuietJob = false;
        }
    } adoptEnd{this, kind == 3};
    if ((kind == 4 || kind == 5) && mEmuMoveLockFd >= 0) { close(mEmuMoveLockFd); mEmuMoveLockFd = -1; }   // syncs may run again
    if (kind == 4) mEmuMovingPkgs.clear();   // nothing waits for it now
    const bool esdeRetry = kind == 3 && mEsdeSdRetry;   // started by esdeSdTick
    if (kind == 3) mEsdeSdRetry = false;
    const bool committed = mFileJobCommitted;   // past its copy: the programs use the card now
    // A move from the menu to the slot's card adopts it too (else that card would be asked about),
    // keeping this device's settings: the move promised nothing is overwritten.
    if (kind == 4 && mEmuSdAdoptingId.empty() && !mSdMoveQuietJob && committed && !cancelled && !mSdMoveRoot.empty()
        && mSdMoveRoot == emuSdSlotCard()) {
        if (sdCardKey(mSdMoveRoot, false, &mEmuSdAdoptingId)) {   // the job read its serial
            char adopted[PROPERTY_VALUE_MAX] = {};
            property_get(kEmuSdCardProp, adopted, "");
            if (!emusync::sameCard(mEmuSdAdoptingId, adopted)) property_set(kEmuSdAppWinsProp, mEmuSdAdoptingId.c_str());
        } else {
            mEmuSdAdoptingId.clear();   // another card is in by now: the home looks at it (emuSdTick)
        }
    }
    if (kind == 4) emuSdAdoptDone(committed && !cancelled);
    if (kind == 4 && mSdMoveQuietJob) {   // the look after a game: what failed is not tried again this boot
        char cur[PROPERTY_VALUE_MAX] = {};
        property_get(kEmuSdFailedProp, cur, "");
        std::string list = cur;
        if (cancelled || !committed) list = "all";
        else
            for (int g : mFileJobFailedGroups)
                if (list != "all" && ("," + list + ",").find("," + std::to_string(g) + ",") == std::string::npos)
                    list += (list.empty() ? "" : ",") + std::to_string(g);
        if (list != cur) property_set(kEmuSdFailedProp, list.c_str());
    }
    if (kind == 5) {   // Overwrite on SD Card
        sdPruneEmpty(kBackupRoot);
        if (mSdMoveOverwriteEsde) {
            esdeGamelistDrain(kEsdeDrainMs);
            esdeStoreReload(true);
        }
        photoShowBanner(cancelled || failed ? trDyn("Some files could not be copied to the microSD card.")
                                            : trDyn("The microSD card's copies were replaced."));
        return;
    }
    bool incomplete, earlierCut;
    size_t keptCut;
    {
        std::lock_guard<std::mutex> lk(mScrapeMutex);
        incomplete = mFileJobIncomplete;
        earlierCut = mFileJobEarlierCut;
        keptCut = mFileJobKeptCut;
    }
    if (kind == 3 && !(committed && incomplete)) {   // else what did not reach the card stays there
        sdRemoveTree(kEsdeStage);
        sdRemoveTree(kEsdeStageMerged);
    }
    // The card's files that the merged copies replaced (a move that did not go through put them back: esdeCardOrigBack).
    if (kind == 3 && committed) sdRemoveTree(kEsdeCardOrig);
    // Move Emulator Files: which emulators were left as they were, and why (each one that could move did).
    std::vector<std::string> summary =
        kind == 4 && !cancelled ? emuMoveSummary(mFileJobProblems, mSdMoveLeftOnCard, true, !sdEmuDir(mSdMoveEmuDirs, "hakux-back").empty())
                                : std::vector<std::string>();
    if (!mSdMoveQuiet && !mSdMoveQuietJob)   // (the look after a game logs them as its notices)
        for (const auto& l : summary) ALOGI("sdmove: %s", l.c_str());
    // Files kept because an earlier move to this card was cut short, whichever of the two is used now.
    auto cutText = [&](size_t n) {
        char msg[600];
        snprintf(msg, sizeof(msg), trDyn("An earlier move to this microSD card was cut short. %zu files that differ from the card's were kept in %s."),
                 n, sdShown(mFileJobBackupRoot).c_str());
        return std::string(msg);
    };
    std::string cutSaid = keptCut > 0 ? cutText(keptCut) : std::string();
    // Setup: a line each on its page; the look after a game: the log; the menu: a dialog. A card
    // adopted: a banner, one short line (the menu's move names them again).
    auto showSummary = [&](const std::string& head) {
        if ((mSdMoveAuto && !mSdMoveAdopt) || mSdMoveQuiet || mSdMoveQuietJob) {
            sdMoveNotice(head);
            for (const auto& l : summary) sdMoveNotice(l);
        } else if (mSdMoveAdopt) {
            photoShowBanner(committed && !mFileJobProblems.empty() ? trDyn("Not all emulators were moved to the microSD card.")
                                                                   : head);
        } else {
            feInfoDialog("Move Emulator Files to microSD", (head.empty() ? std::string() : head + "\n") + sdJoinLines(summary, "\n"));
        }
    };
    // Where the summary is one line, or only in the log: a save the player misses may be there.
    auto cutBanner = [&]() {
        if (!cutSaid.empty() && (mSdMoveAdopt || mSdMoveQuietJob)) photoShowBanner(cutSaid);
    };
    if (cancelled || !committed) {   // the card got back what it had; nothing else changed
        // Why first (setup: e.g. no room on the card), then which emulators were left and why.
        std::string why;
        if (mSdMoveAuto) { std::lock_guard<std::mutex> lk(mScrapeMutex); why = mScrapeError; }
        if (!cancelled && mFileJobAllOut && !mFileJobProblems.empty()) why = trDyn("None of the emulators could be moved.");
        if (why.empty())
            why = cancelled ? trDyn("Moving was cancelled. Nothing was changed.")
                            : trDyn("Some files could not be copied. Nothing was changed.");
        if (esdeRetry) {   // setup's choice, at the home: a failure's why in the log, a cancel's in a banner
            if (!cancelled) sdMoveNotice(why);
            mSdMoveQuietJob = false;   // (esdeHomeMoveEnd's banners show)
            if (cancelled) sdMoveNotice(why);
            esdeHomeMoveEnd(cancelled);
            return;
        }
        if (!cutSaid.empty()) summary.push_back(cutSaid);
        if (!summary.empty()) {
            showSummary(why);
            cutBanner();
            return;
        }
        sdMoveNotice(why);
        return;
    }
    std::vector<std::string> switched;   // Vita3K or Azahar now on its -from-microsd folder (below): said last too
    // OA-60: the systems in this device's store reach the card as the move always carried them.
    if (kind == 3) systemsToMovedCard(mSdMoveCard + "/nano/systems.json");
    if (kind == 3 && incomplete) {
        ALOGW("sdmove: ES-DE moved in part; Nano's own files and %s kept", kEsdeStage);
        esdeGamelistDrain(kEsdeDrainMs);
        esdeStoreReload(false);
        esdeAddCardSystems();
    } else if (kind == 3) {
        // Nano's own copies of what is now in the ES-DE folder (the game emulators stay: OA-46).
        for (const char* f : {"/data/system/nano_favorites.txt", "/data/system/nano_esde_unfavorites.txt",
                              "/data/system/nano_hidden_games.txt", "/data/system/nano_collections.txt",
                              "/data/system/nano_scrape/names.json"})
            unlink(f);
        // The labels went with them, when they read (wiibmap53); one that did not is left in place.
        {
            std::string labels;
            if (sdReadFile(bmap::labels::kInternalPath, &labels) && sdadopt::itemsReadable(labels) &&
                bmap::labels::fileMovable(labels))
                unlink(bmap::labels::kInternalPath);
        }
        if (mSdMoveOldScrapeDir != mSdMoveCard + "/nano") unlink((mSdMoveOldScrapeDir + "/index.json").c_str());
        esdeGamelistDrain(kEsdeDrainMs);
        esdeStoreReload(false);
        esdeAddCardSystems();
        ALOGI("sdmove: ES-DE folder now %s (%zu clashes)", mSdMoveCard.c_str(), mFileJobConflicts.size());
    } else if (kind == 4) {
        property_set(kEmuSdProp, "1");   // from now on kept there: a card that comes in is adopted
        const bool raFailed = std::find(mFileJobFailedGroups.begin(), mFileJobFailedGroups.end(), kGroupRetroArch)
                              != mFileJobFailedGroups.end();
        if (mSdMoveRaIncluded && !raFailed) retroarchFolderFinish();
        // Vita3K and Azahar brought back to internal storage (internalonly-3): the card's copy is kept, and said so.
        for (const char* key : {"vita3k", "azahar"}) {
            const int g = strcmp(key, "vita3k") == 0 ? kGroupVita3k : kGroupAzahar;
            if (!mSdMoveEmuDirs.count(key) || std::find(mFileJobFailedGroups.begin(), mFileJobFailedGroups.end(), g) != mFileJobFailedGroups.end())
                continue;
            char msg[400];
            snprintf(msg, sizeof(msg), trDyn("%s's files are on internal storage now. The copy on the microSD card was kept; delete it yourself when you do not need it."),
                     groupName(g));
            sdMoveNotice(msg);
            // Its own folder held files, so the card's went beside it (<folder>-from-microsd,
            // internalonly-2) and the emulator now uses those: said, with where its own folder is
            // (kept as it was), never a silent switch. Shown again last (below), as a banner the
            // move's closing line would otherwise replace.
            const std::string& to = mSdMoveEmuDirs[key];
            const size_t sl = strlen(emusync::kReturnSuffix);
            if (to.size() > sl && to.compare(to.size() - sl, sl, emusync::kReturnSuffix) == 0) {
                char line[600];
                snprintf(line, sizeof(line), trDyn("%s now uses the files from the microSD card, in %s. Its own folder, %s, was kept as it was."),
                         groupName(g), sdShown(to).c_str(), sdShown(to.substr(0, to.size() - sl)).c_str());
                ALOGW("sdmove: %s now uses %s; its own folder %s held files and was kept", groupName(g), to.c_str(),
                      to.substr(0, to.size() - sl).c_str());
                sdMoveNotice(line);
                switched.push_back(line);
            }
        }
        // BIOS files installed before land where the emulators now look (only if any were installed).
        biosReinstallFromManifest();
    }
    std::string problem;   // the move went through, but not all of it
    if (failed > 0) {
        std::lock_guard<std::mutex> lk(mScrapeMutex);
        problem = mScrapeError;
    }
    if (!mFileJobConflicts.empty() && mSdMoveAuto && incomplete) {
        // Setup, a move that stopped part way: the internal copies stay where they are.
        mFileJobConflicts.clear();
        char msg[600];
        snprintf(msg, sizeof(msg), trDyn("Some files did not reach the microSD card. Their internal copies are in %s."),
                 sdShown(mFileJobBackupRoot).c_str());
        sdMoveNotice(msg);
        ALOGW("sdmove: setup: move incomplete, internal copies kept in %s", mFileJobBackupRoot.c_str());
    } else if (!mFileJobConflicts.empty() && mSdMoveQuietJob) {
        // The look after a game: an emulator that ran before it was pointed at the card (its folder
        // did not exist yet) may have saved a game the card also has: the card's copy is used, and
        // the internal one is kept in the backup rather than deleted.
        ALOGW("sdmove: %zu clashes with the card kept in %s", mFileJobConflicts.size(), mFileJobBackupRoot.c_str());
        mFileJobConflicts.clear();
    } else if (!mFileJobConflicts.empty() && mSdMoveAuto) {
        // Setup: the card's copies stay and the internal ones go, without asking; one only goes
        // when the card's copy is there. A clash between two files of this move (sameJob) keeps its
        // backup: that is the only copy of a different file. So do all of them on a card that an earlier
        // move, from this device or another, left part way: the card's file may be torn. The next move
        // waits for this.
        std::vector<FileConflict> conflicts;
        conflicts.swap(mFileJobConflicts);
        std::vector<FileConflict> drop;
        size_t kept = 0, keptForCut = 0;
        for (auto& c : conflicts) {
            if (c.sameJob) kept++;
            else if (earlierCut) keptForCut++;
            else drop.push_back(std::move(c));
        }
        ALOGI("sdmove: setup: %zu clashes with the card deleted; kept: %zu within the move, %zu as an earlier move was cut short",
              drop.size(), kept, keptForCut);
        if (keptForCut > 0) cutSaid = cutText(keptCut + keptForCut);   // said below
        if (kept > 0) {
            char msg[600];
            snprintf(msg, sizeof(msg), trDyn("%zu files with the same name as another moved file were kept in %s."),
                     kept, sdShown(mFileJobBackupRoot).c_str());
            sdMoveNotice(msg);
        }
        const std::string root = mFileJobBackupRoot;
        auto state = std::make_shared<SdAutoDelState>();
        mSdAutoDel.st = state;
        std::thread([state, drop, root]() {
            for (const auto& c : drop) {
                if (state->cancel.load()) break;   // Nano is going: the rest stays in the backup
                if (sdCardCopyThere(c)) unlink(c.backup.c_str());
            }
            if (!state->cancel.load()) {
                sdPruneEmpty(root);              // this move's part of Nano Backup
                rmdir(kBackupRoot);              // and Nano Backup itself once nothing is left in it
            }
            state->done.store(true);
        }).detach();
    }
    if (!mFileJobConflicts.empty()) {
        // Only the emulators left as they were: the dialog has much to say already.
        const std::vector<std::string> left =
            kind == 4 ? emuMoveSummary(mFileJobProblems, mSdMoveLeftOnCard, false, !sdEmuDir(mSdMoveEmuDirs, "hakux-back").empty())
                      : std::vector<std::string>();
        std::string say = left.empty() ? problem : sdJoinLines(left, " ") + (problem.empty() ? "" : " " + problem);
        if (!switched.empty()) say = sdJoinLines(switched, " ") + (say.empty() ? "" : " " + say);
        if (!cutSaid.empty()) say = cutSaid + (say.empty() ? "" : " " + say);
        sdMoveConflictDialog(kind, say);
        return;
    }
    if (esdeRetry) {   // setup's choice, done at the home: one short line, the rest in the log
        if (!problem.empty()) ALOGW("sdmove: %s", problem.c_str());
        if (packageInstalled(kEsdePkg))   // its internal folder is gone: ES-DE asks where it is
            feInfoDialog("ES-DE Moved", trDyn("ES-DE asks for its folder the next time it starts: choose ES-DE on the microSD card."));
        else
            photoShowBanner(trDyn("Thimsy now uses the ES-DE folder on the microSD card."));
        return;
    }
    if (kind == 4 && !cutSaid.empty()) summary.push_back(cutSaid);
    if (!summary.empty()) {
        showSummary(trDyn("Emulator settings moved to the microSD card"));
        sdMoveNotice(problem);
    } else if (mSdMoveAuto) {
        sdMoveNotice(kind == 3 ? trDyn("ES-DE moved to the microSD card") : trDyn("Emulator settings moved to the microSD card"));
        sdMoveNotice(cutSaid);
        sdMoveNotice(problem);
    } else if (!problem.empty()) {
        photoShowBanner(problem.c_str());
    } else if (kind == 3 && packageInstalled(kEsdePkg)) {
        feInfoDialog("ES-DE Moved", trDyn("ES-DE asks for its folder the next time it starts: choose ES-DE on the microSD card."));
    } else {
        photoShowBanner(kind == 3 ? trDyn("ES-DE moved to the microSD card") : trDyn("Emulator settings moved to the microSD card"));
    }
    // The emulator switched to its -from-microsd folder: the last banner (setup's page has its lines
    // already). Not over a line that says something was left out.
    if (problem.empty() && mFileJobProblems.empty() && !(mSdMoveAuto && !mSdMoveAdopt))
        sdMoveNotice(sdJoinLines(switched, " "));
    cutBanner();
}

// The clashes of a move (mFileJobConflicts): where their internal copies are, and what to do with them.
void NanoMenu::sdMoveConflictDialog(int kind, const std::string& problem) {
    mSdMoveConflictKind = kind;
    // Clashes with a file the card had, and between two files of this move (sameJob: the backup is
    // the only copy of the other one, which no choice here deletes).
    size_t same = 0;
    for (const auto& c : mFileJobConflicts) if (c.sameJob) same++;
    const size_t card = mFileJobConflicts.size() - same;
    char body[700];
    std::string text;
    if (card > 0) {
        snprintf(body, sizeof(body),
                 trDyn("Not all files were moved: %zu clashed with a file on the microSD card, so the card's copy was "
                       "kept. The internal copies are in %s."),
                 card, sdShown(mFileJobBackupRoot).c_str());
        text = body;
    }
    if (same > 0) {
        snprintf(body, sizeof(body),
                 trDyn("%zu files had the same name as another moved file. They are kept in %s, whatever you choose."),
                 same, sdShown(mFileJobBackupRoot).c_str());
        text += (text.empty() ? "" : " ") + std::string(body);
    }
    if (!problem.empty()) text += " " + problem;
    if (kind == 3 && packageInstalled(kEsdePkg))
        text += std::string(" ") + trDyn("ES-DE asks for its folder the next time it starts: choose ES-DE on the microSD card.");
    mPs3DlgOptions.clear(); mPs3DlgSwatch.clear();
    mPs3DlgSlider = false; mPs3DlgKind = 0; mPs3DlgType = 1; mPs3DlgThemeKey = 65; mPs3DlgBinding = nullptr;
    mPs3DlgIllust = 0; mPs3DlgNotice.clear(); mPs3DlgRomInfo = false; mPs3DlgAppInfo = false;
    mPs3DlgTitle = "Not All Files Were Moved"; mPs3DlgBody = text;
    mPs3DlgOptions.push_back("Keep Files");             mPs3DlgSwatch.push_back(-1);
    mPs3DlgOptions.push_back("Delete Internal Copies"); mPs3DlgSwatch.push_back(-1);
    mPs3DlgOptions.push_back("Overwrite on SD Card");   mPs3DlgSwatch.push_back(-1);
    mPs3DlgSel = 0; mPs3DlgOrigSel = 0;
    mPs3DlgIconTex = 0; mPs3DlgIconNmap = nmapForIcon(62);
    mPs3DlgIconR = mPs3DlgIconG = mPs3DlgIconB = 1.0f;
    mPs3DlgActive = true; mPs3DlgAnim = 0.0f; mPs3DlgClosing = false; mPs3DlgBlurValid = false;
}

// The clash prompt (theme key 65): 0 Keep Files, 1 Delete Internal Copies, 2 Overwrite on SD Card.
void NanoMenu::sdMoveConflictChoice(int sel) {
    std::vector<FileConflict> conflicts;
    conflicts.swap(mFileJobConflicts);
    if (sel == 1) {
        std::thread([conflicts]() {
            // A clash within the move keeps its backup: the only copy of a different file. So does
            // one whose card copy has gone or changed since (the card pulled out meanwhile?).
            for (const auto& c : conflicts) if (!c.sameJob && sdCardCopyThere(c)) unlink(c.backup.c_str());
            sdPruneEmpty(kBackupRoot);   // the backup folders left empty
        }).detach();
        photoShowBanner(trDyn("Internal copies deleted"));
    } else if (sel == 2) {
        // Only over what the card had before: a clash between two files of this move keeps the one
        // copied (its original is gone), and the other stays in the backup.
        mSdMoveOverwriteEsde = mSdMoveConflictKind == 3;
        mSdMoveOverwriteRa = mSdMoveConflictKind == 4 && mSdMoveRaIncluded
                             && std::find(mFileJobFailedGroups.begin(), mFileJobFailedGroups.end(), kGroupRetroArch)
                                    == mFileJobFailedGroups.end();
        std::vector<FileCopyPair> pairs;
        std::vector<FileConflict> kept;
        for (const auto& c : conflicts) {
            if (c.sameJob) { kept.push_back(c); continue; }
            FileCopyPair p{c.backup, c.dst};
            p.overwrite = true;
            p.move = true;
            // A restored RetroArch file names the internal folders: the relocation rewrites its configs
            // again (worker thread) before the backup copies go.
            if (mSdMoveOverwriteRa && !mFileJobTo.empty() && c.dst.compare(0, mFileJobTo.size() + 1, mFileJobTo + "/") == 0)
                p.group = kGroupRetroArch;
            if (mSdMoveConflictKind == 4) {   // so do Flycast's and ARMSX2's
                const std::string fly = sdEmuDir(mSdMoveEmuDirs, "flycast"), ps2 = sdEmuDir(mSdMoveEmuDirs, "armsx2");
                for (const char* f : kFlycastCfgFiles) if (!fly.empty() && c.dst == fly + f) p.group = kGroupFlycast;
                for (const char* f : kArmsx2IniFiles) if (!ps2.empty() && c.dst == ps2 + f) p.group = kGroupArmsx2;
            }
            pairs.push_back(p);
        }
        if (pairs.empty()) { photoShowBanner(trDyn("Internal copies kept in Nano Backup")); return; }
        mFileJobStopPkgs.clear();
        if (mSdMoveConflictKind == 4)
            for (const char* pkg : {"com.retroarch.aarch64", kPpssppPkg, kFlycastPkg, kMupenPkg, kArmsx2Pkg,
                                    kScummvmPkg, kVita3kPkg, kDolphinPkg, kAzaharPkg, kHakuxPkg, kSeedlessPkg, kWatermelonPkg})
                mFileJobStopPkgs.push_back(pkg);
        else
            mFileJobStopPkgs.push_back(kEsdePkg);
        // The card's gamelists may be among the files put back: Nano's edits to them written first. A
        // write still running (a computer's copy holds the card) would land over the copy put back, so
        // the choice is asked again then, as esdeMoveStart refuses a move.
        const bool drained = !mSdMoveOverwriteEsde || esdeGamelistDrain(kEsdeDrainMs);
        if (!drained) photoShowBanner(trDyn("A file operation is running. Try again when it finishes."));
        // No settings sync or other move of emulator files meanwhile, as during the move itself.
        bool locked = true;
        const bool lockHere = drained && mSdMoveConflictKind == 4 && mEmuMoveLockFd < 0;
        if (lockHere) {
            mEmuMoveLockFd = open(kEmuMoveLock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
            for (int i = 0; mEmuMoveLockFd >= 0 && !(locked = flock(mEmuMoveLockFd, LOCK_EX | LOCK_NB) == 0) && i < 10; i++)
                usleep(50000);
            locked = locked && mEmuMoveLockFd >= 0;
            if (!locked) photoShowBanner(trDyn("A file operation is running. Try again when it finishes."));
        }
        if (!drained || !locked || !fileCopyStart(5, "Overwrite on SD Card", std::move(pairs))) {   // the choice again
            if (lockHere && mEmuMoveLockFd >= 0) { close(mEmuMoveLockFd); mEmuMoveLockFd = -1; }
            mFileJobStopPkgs.clear();
            mFileJobConflicts.swap(conflicts);
            sdMoveConflictDialog(mSdMoveConflictKind, std::string());
            mPs3DlgKeepOpen = true;   // opened from the clash dialog's accept
        } else if (!kept.empty()) ALOGI("sdmove: %zu clashes within the move stay in the backup", kept.size());
    } else {
        photoShowBanner(trDyn("Internal copies kept in Nano Backup"));
    }
}

void NanoMenu::openConfirmDialog(int key, const char* title, const std::string& body, const char* yes) {
    mPs3DlgOptions.clear(); mPs3DlgSwatch.clear();
    mPs3DlgSlider = false; mPs3DlgKind = 0; mPs3DlgType = 1; mPs3DlgThemeKey = key; mPs3DlgBinding = nullptr;
    mPs3DlgIllust = 0; mPs3DlgNotice.clear(); mPs3DlgRomInfo = false; mPs3DlgAppInfo = false;
    mPs3DlgTitle = title; mPs3DlgBody = body;
    mPs3DlgOptions.push_back("Cancel"); mPs3DlgSwatch.push_back(-1);
    mPs3DlgOptions.push_back(yes);      mPs3DlgSwatch.push_back(-1);
    mPs3DlgSel = 0; mPs3DlgOrigSel = 0;
    mPs3DlgIconTex = 0; mPs3DlgIconNmap = nmapForIcon(62);
    mPs3DlgIconR = mPs3DlgIconG = mPs3DlgIconB = 1.0f;
    mPs3DlgActive = true; mPs3DlgAnim = 0.0f; mPs3DlgClosing = false; mPs3DlgBlurValid = false;
}

}  // namespace android
