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

// Linux's EmulatorPaths (nano/platform/seams/EmulatorPaths.h, CU-EMU-DEFS): every answer from the
// emulator definitions (Emulators.h emulatorDefinitions(), loaded once per process) and the Linux
// layout (LIBRARY-FORMAT.md 4.15 to 4.19). Nothing here names an emulator's folder: the definitions
// do. The two names it keeps are the rows' own: the DraStic rows are DraStic's (its Android package
// com.dsemu.drastic, which its definition lists), and the BIOS slots are the installer's.

#define LOG_TAG "ThimsyEmulatorPaths"

#include "platform/seams/EmulatorPaths.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

#include "Emulators.h"
#include "NanoBiosWorker.h"
#include "NanoEmuDefs.h"
#include "NanoPlatform.h"
#include "Volumes.h"

namespace nanolinux {

namespace emudefs = android::nanoemudefs;

const char kBiosManifestDir[] = "/storage/.config/thimsy/nano_bios";

namespace {

// DraStic's Android package: the DraStic rows are about it, on both platforms.
constexpr const char* kDrasticPackage = "com.dsemu.drastic";
// Where DraStic keeps its files when its definition names no data folder (ROCKNIX's layout).
constexpr const char* kDrasticFallbackDir = "/storage/.config/drastic";

// tmpl with {card} and {home} filled; "" when it needs the card and none is in use.
std::string fill(const std::string& tmpl, const std::string& card, const std::string& home) {
    std::map<std::string, std::string> vars;
    if (!card.empty()) vars["card"] = card;
    if (!home.empty()) vars["home"] = home;
    std::string out, error;
    return emudefs::expand(tmpl, vars, &out, &error) ? out : std::string();
}

}  // namespace

void biosLayoutFor(const std::string& cardRoot, const std::vector<emudefs::Definition>& defs,
                   const emudefs::DeviceFacts& facts, const std::string& root, android::nanobios::Layout* layout) {
    layout->manifestDir = kBiosManifestDir;
    layout->packagesList.clear();
    auto shared = std::make_shared<const std::vector<emudefs::Definition>>(defs);
    layout->installed = [shared, facts, root](const std::string& package) {
        return runnableDefinition(*shared, package, facts, root) != nullptr;
    };
    layout->slotDirs.clear();
    layout->scummvmIni.clear();
    layout->scummvmExtraDefault.clear();
    layout->yaba2Ini.clear();
    for (const emudefs::Definition& d : defs) {
        for (const emudefs::BiosTarget& t : d.bios) {
            if (layout->slotDirs.count(t.slot)) continue;   // the first definition's target wins
            const std::string dir = fill(cardRoot.empty() && !t.noCardDir.empty() ? t.noCardDir : t.dir, cardRoot,
                                         d.configHome);
            if (dir.empty()) continue;
            if (t.slot == "scummvm") {
                layout->scummvmExtraDefault = dir;   // used while ScummVM's settings set no extrapath
                continue;
            }
            layout->slotDirs[t.slot] = dir;
            // Its bios= names a file of this folder, so both come from the one definition.
            if (t.slot == "yabasanshiro2") layout->yaba2Ini = d.configMain;
        }
        if (layout->scummvmIni.empty() && d.gameList == "scummvm_ini") layout->scummvmIni = d.configMain;
    }
    layout->allowedRoots = {"/storage"};   // the cards (/storage/<id>) and the system card's /storage/.config
}

bool romSeedInstalledFor(const std::vector<emudefs::Definition>& defs, const emudefs::DeviceFacts& facts,
                         const std::string& root, const std::string& package) {
    return runnableDefinition(defs, package, facts, root) != nullptr;
}

namespace {

// Joey64's Android package; its Linux build keeps Android's relative paths under its root (JOEY64_HOME).
constexpr const char* kJoey64Package = "com.joeysretro.joey64";
constexpr const char* kJoey64DataStoreRel = "/files/datastore/launcher_settings.preferences_pb";

}  // namespace

std::string romSeedSettingsFileFor(const std::vector<emudefs::Definition>& defs, const std::string& package) {
    // The writers whose settings format the Linux build shares (SYNC54 slice 2, the owner
    // writer-list question in DECISIONS.md CU-SYNC54-7): Flycast's emu.cfg and PPSSPP's
    // ppsspp.ini, both plain-path writers with no grant, and Joey64's launcher DataStore, whose
    // Linux key takes plain paths (CU-JOEY64-LINUX-5, amending CU-SYNC54-7). Every other
    // writer's file is an Android app's (a library, shared_prefs), so it answers "" and is inert.
    const char* want = nullptr;
    const bool joey64 = package == kJoey64Package;
    if (package == "com.flycast.emulator") want = "emu.cfg";
    else if (package == "org.ppsspp.ppsspp" || package == "org.ppsspp.ppssppgold") want = "ppsspp.ini";
    else if (joey64) want = "launcher_settings.preferences_pb";
    else return std::string();
    const emudefs::Definition* d = emudefs::byPackage(defs, package);
    if (!d || d->configHome.empty() || (!joey64 && d->configMain.empty())) return std::string();
    std::string home = d->configHome;
    while (home.size() > 1 && home.back() == '/') home.pop_back();
    const std::string file = joey64 ? home + kJoey64DataStoreRel : d->configMain;
    // Under /storage and under the definition's own config home, the writer's file name,
    // and no ".." or empty part: the seeding edits exactly the file the definition names
    // for this emulator, never a path a definition points elsewhere.
    if (file.compare(0, 9, "/storage/") != 0 || file.compare(0, home.size() + 1, home + "/") != 0) return std::string();
    const size_t slash = file.find_last_of('/');
    if (slash == std::string::npos || file.substr(slash + 1) != want) return std::string();
    for (size_t at = 0; at < file.size();) {
        const size_t next = file.find('/', at + 1);
        const std::string part = file.substr(at + 1, next == std::string::npos ? std::string::npos : next - at - 1);
        if (part.empty() || part == "." || part == "..") return std::string();
        if (next == std::string::npos) break;
        at = next;
    }
    return file;
}

std::string seedlessDataDirFor(const std::vector<emudefs::Definition>& defs, const emudefs::DeviceFacts& facts,
                               const std::string& root) {
    const emudefs::Definition* d = runnableDefinition(defs, kSeedlessPackage, facts, root);
    if (!d) return std::string();
    std::string home = d->configHome;
    while (home.size() > 1 && home.back() == '/') home.pop_back();
    // Under /storage, as every Linux config home (LIBRARY-FORMAT.md 4.15): never a path a user
    // definition points elsewhere, which Nano would then write into.
    if (home.compare(0, 9, "/storage/") != 0 || home.find("/../") != std::string::npos
        || home.size() < 4 || home.compare(home.size() - 3, 3, "/..") == 0)
        return std::string();
    return home;
}

long long seedlessPrefsVersion(const std::string& text) {
    size_t a = 0, b = text.size();
    while (a < b && (text[a] == ' ' || text[a] == '\t' || text[a] == '\n' || text[a] == '\r')) a++;
    while (b > a && (text[b - 1] == ' ' || text[b - 1] == '\t' || text[b - 1] == '\n' || text[b - 1] == '\r')) b--;
    if (a == b || b - a > 18) return -1;
    long long v = 0;
    for (size_t i = a; i < b; i++) {
        if (text[i] < '0' || text[i] > '9') return -1;
        v = v * 10 + (text[i] - '0');
    }
    return v;
}

void dsLayoutPlacesFor(const std::string& pkg, const std::vector<emudefs::Definition>& defs,
                       const emudefs::DeviceFacts& facts, const std::string& root,
                       const android::nanodsl::Screens& screens, const std::string& prefsVersion,
                       const std::set<std::string>& running, android::nanodsl::Places* p) {
    if (pkg != kSeedlessPackage) return;   // WatermelonDS and Azahar have no Linux definition
    const std::string data = seedlessDataDirFor(defs, facts, root);
    if (data.empty()) return;
    p->screens = screens;
    if (p->screens.mode == android::nanodsl::Mode::kDual) {   // never: one output per game on Linux
        p->screens.mode = android::nanodsl::Mode::kDocked;
        p->screens.second = android::nanodsl::Size{};
    }
    p->running = running;
    p->seedlessData = data;
    p->seedlessVersion = seedlessPrefsVersion(prefsVersion);
    p->seedlessDual = false;
    p->seedlessRotation = 0;   // Thimsy's SDL turns the window: the panel, and the user's Screen Orientation
    p->melonVersion = -1;
    p->melonShader = false;
    p->azaharShader = false;
    p->io = plainFileIo(root);
}

namespace {

bool readPlain(const std::string& full, std::string* out) {
    const int fd = open(full.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (16 << 20)) {
        close(fd);
        return false;
    }
    out->clear();
    char buf[16384];
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) out->append(buf, (size_t)n);
    close(fd);
    return n == 0;
}

// The file replaced through a temporary beside it: written, synced, renamed over. errno, 0 when done.
int replacePlain(const std::string& full, const std::string& text, bool mustExist) {
    struct stat st;
    mode_t mode = 0644;
    if (lstat(full.c_str(), &st) == 0) {
        if (!S_ISREG(st.st_mode)) return EINVAL;   // a link or a folder is never written through
        mode = st.st_mode & 07777;
    } else if (mustExist) {
        return errno;
    }
    const std::string tmp = full + ".thimsy-tmp";
    unlink(tmp.c_str());
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
    if (fd < 0) return errno;
    size_t done = 0;
    while (done < text.size()) {
        const ssize_t n = write(fd, text.data() + done, text.size() - done);
        if (n <= 0) {
            const int err = n < 0 ? errno : EIO;
            close(fd);
            unlink(tmp.c_str());
            return err;
        }
        done += (size_t)n;
    }
    if (fchmod(fd, mode) != 0 || fsync(fd) != 0) {
        const int err = errno;
        close(fd);
        unlink(tmp.c_str());
        return err;
    }
    close(fd);
    if (rename(tmp.c_str(), full.c_str()) != 0) {
        const int err = errno;
        unlink(tmp.c_str());
        return err;
    }
    return 0;
}

}  // namespace

android::nanodsl::Io plainFileIo(const std::string& root) {
    android::nanodsl::Io io;
    io.read = [root](const std::string& path, std::string* out) { return readPlain(root + path, out); };
    io.write = [root](const std::string& path, const std::string& text) {
        std::string old;
        if (readPlain(root + path, &old) && old == text) return 0;
        return replacePlain(root + path, text, true);
    };
    io.create = [root](const std::string& path, const std::string& text) {
        return replacePlain(root + path, text, false);
    };
    io.isDir = [root](const std::string& path) {
        struct stat st;
        return stat((root + path).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    };
    io.mkdirs = [root](const std::string& path) {
        const std::string full = root + path;
        for (size_t i = root.size() + 1; i <= full.size(); i++) {
            if (i != full.size() && full[i] != '/') continue;
            const std::string part = full.substr(0, i);
            struct stat st;
            if (stat(part.c_str(), &st) == 0) {
                if (!S_ISDIR(st.st_mode)) return ENOTDIR;
                continue;
            }
            if (mkdir(part.c_str(), 0755) != 0 && errno != EEXIST) return errno;
        }
        return 0;
    };
    return io;
}

bool romSeedPlainFoldersFor(const std::vector<emudefs::Definition>& defs, const std::string& package) {
    return package == kJoey64Package && !romSeedSettingsFileFor(defs, package).empty();
}

bool romSeedWriterOnPlatformFor(const std::vector<emudefs::Definition>& defs, const std::string& package) {
    return package == "com.retroarch.aarch64" || !romSeedSettingsFileFor(defs, package).empty();
}

std::string retroarchDefaultDirFor(const std::vector<emudefs::Definition>& defs, bool state) {
    const emudefs::Definition* ra = emudefs::libretroFrontend(defs);
    if (!ra || ra->configHome.empty()) return std::string();
    std::string home = ra->configHome;
    while (home.size() > 1 && home.back() == '/') home.pop_back();
    if (home == "/") home.clear();   // not "//saves"
    return home + (state ? "/states" : "/saves");
}

bool drasticFolderRowsFor(const std::vector<emudefs::Definition>& defs, const emudefs::DeviceFacts& facts,
                          const std::string& root) {
    const emudefs::Definition* d = runnableDefinition(defs, kDrasticPackage, facts, root);
    return d && d->origin == emudefs::Origin::Image;
}

}  // namespace nanolinux

namespace nanoseam {

namespace emudefs = android::nanoemudefs;

namespace {

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

const std::vector<emudefs::Definition>& defs() { return nanolinux::emulatorDefinitions().defs; }

const emudefs::Definition* drastic() {
    return nanolinux::runnableDefinition(defs(), nanolinux::kDrasticPackage, nanolinux::deviceFacts());
}

std::string folderOf(const emudefs::Definition* d, const char* name) {
    if (!d) return std::string();
    auto it = d->folders.find(name);
    return it == d->folders.end() ? std::string() : it->second;
}

}  // namespace

const char kDrasticDataFolderDesc[] =
    "Where DraStic keeps your DS saves and save states. Default is DraStic's own folder on the system card; pick any "
    "folder on the card, removable media or a network share and DS games will read and write there. Existing files "
    "are not moved. Applies to the next game launch. Pick Use Default Folder to reset.";
const char kDrasticCheatsFolderDesc[] =
    "Where you can add your own DS cheat databases (usrcheat.dat files) for DraStic. Default is the cheats folder "
    "inside the DraStic data folder. Applies to the next game launch. Pick Use Default Folder to reset.";

bool scummvmListsGames(const std::string& package) {
    const emudefs::Definition* d = emudefs::byPackage(defs(), package);
    return d && d->gameList == "scummvm_ini";
}

std::string scummvmIniPath(const std::string& package) {
    const emudefs::Definition* d = emudefs::byPackage(defs(), package);
    return d && d->gameList == "scummvm_ini" ? d->configMain : std::string();
}

bool scummvmGone(const std::string& package) {
    return nanolinux::runnableDefinition(defs(), package, nanolinux::deviceFacts()) == nullptr;
}

bool drasticFolderRows() { return nanolinux::drasticFolderRowsFor(defs(), nanolinux::deviceFacts()); }

std::string drasticDataDir() {
    const std::string v = prop("persist.gammaos.drastic.data_dir");
    if (!v.empty() && v[0] == '/') return v;
    const std::string d = folderOf(drastic(), "data");
    return d.empty() ? std::string(nanolinux::kDrasticFallbackDir) : d;
}

std::string drasticCheatsDir() {
    const std::string v = prop("persist.gammaos.drastic.cheats_dir");
    if (!v.empty() && v[0] == '/') return v;
    // The default follows a chosen data folder, as on Android ("the cheats folder inside the DraStic
    // data folder"); the definition's own cheats folder is the default of its default data folder.
    const std::string data = prop("persist.gammaos.drastic.data_dir");
    if (!data.empty() && data[0] == '/') return data + "/cheats";
    const std::string c = folderOf(drastic(), "cheats");
    return c.empty() ? drasticDataDir() + "/cheats" : c;
}

std::string contentExtensions(const std::string& coreSo, const std::string& package) {
    static std::mutex mu;
    static std::map<std::string, std::string> cache;   // a core's list, read from its info file once
    if (!coreSo.empty()) {
        const std::string core = emudefs::coreFromPath(coreSo);
        if (core.empty()) return std::string();
        {
            std::lock_guard<std::mutex> lock(mu);
            auto it = cache.find(core);
            if (it != cache.end()) return it->second;
        }
        const emudefs::Definition* ra = emudefs::libretroFrontend(defs());
        const std::string exts = ra ? emudefs::joinExtensions(emudefs::extensionsFor(*ra, core)) : std::string();
        std::lock_guard<std::mutex> lock(mu);
        cache[core] = exts;
        return exts;
    }
    const emudefs::Definition* d = emudefs::byPackage(defs(), package);
    return d ? emudefs::joinExtensions(d->extensions) : std::string();
}

void biosLayout(android::nanobios::Layout* layout) {
    nanolinux::biosLayoutFor(nanoplat::get().volumes ? nanoplat::get().volumes->cardRoot() : std::string(),
                             defs(), nanolinux::deviceFacts(), std::string(), layout);
}

std::string biosManifestDir() { return nanolinux::kBiosManifestDir; }

// romseed on Linux (C2, SYNC54 slice 2): an emulator is installed when its definition can run
// here, by the rule the BIOS installer uses (romSeedInstalledFor). RetroArch's config is the
// menu's (Launcher seam); the other writers that run here are those with a settings file
// (romSeedSettingsFileFor: Flycast, PPSSPP, Joey64); the rest are Android apps' and inert.
bool romSeedInstalled(const std::string& package) {
    return nanolinux::romSeedInstalledFor(defs(), nanolinux::deviceFacts(), std::string(), package);
}
bool romSeedWriterOnPlatform(const std::string& package) {
    return nanolinux::romSeedWriterOnPlatformFor(defs(), package);
}
std::string romSeedSettingsFile(const std::string& package) {
    return nanolinux::romSeedSettingsFileFor(defs(), package);
}
bool romSeedPlainFolders(const std::string& package) { return nanolinux::romSeedPlainFoldersFor(defs(), package); }
std::string romSeedVersionNoteFile(const std::string& /*package*/) { return std::string(); }
// Ready for seeding on Linux (review fix for #53; the firmware's test reads Android's storage and
// bridge keys, which nothing on Linux writes, so the seeding never ran): Nano's first frame is out
// (ControlKeys publishes sys.boot_completed then), the boot's first drive scan has happened and the
// session's drive list has been read with no drive still on its way (Volumes.h's drivesSettled). No
// drive at all is ready too, once that scan has found none: internal storage is the data partition,
// there from the start. The scan comes after the first frame (rcD's D10cards, and D60firstboot's
// games drive on a first boot), and the session's list is empty until then: seeding on that list
// (review round 2, S1) ran once as for a device with no games drive.
bool romSeedReady() {
    if (!property_get_bool("sys.boot_completed", false)) return false;
    nanoplat::Volumes* volumes = nanoplat::get().volumes.get();
    return volumes != nullptr && nanolinux::drivesSettled(*volumes);
}
// The same drives, for the split-off folders heal: a look at a card not mounted yet would find no
// games there and end the heal for good.
bool romFoldersReady() { return romSeedReady(); }
// RetroArch's "default" folders on Linux (CU-W40-C1-7): saves/ and states/ beside its config,
// from its definition (retroarchDefaultDirFor). The shipped retroarch.cfg keeps saves and states
// beside the ROM (savefiles_in_content_dir, LIBRARY-FORMAT.md 4.17), which overrides these; they
// are where Nano looks when a user turns that off and leaves the folder "default".
std::string retroarchDefaultSaveDir() { return nanolinux::retroarchDefaultDirFor(defs(), false); }
std::string retroarchDefaultStateDir() { return nanolinux::retroarchDefaultDirFor(defs(), true); }

// SeedlessDS's folder (parity-17): its definition's config.home, "" with no runnable definition.
// dsLayoutPlaces is in DsLayoutPlaces.cpp: it measures the output, which this file does not link.
std::string seedlessDataDir() { return nanolinux::seedlessDataDirFor(defs(), nanolinux::deviceFacts(), std::string()); }

}  // namespace nanoseam
