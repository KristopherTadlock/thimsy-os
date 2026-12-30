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

// The Linux launcher: see Launcher.h.

#define LOG_TAG "ThimsyLauncher"

#include "Launcher.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

#include "Emulators.h"        // emulatorDefinitions, deviceFacts
#include "GamePause.h"        // stagePath, sendStageVerb: a failed switch closes the launch
#include "NanoDiscs.h"        // where RetroArch keeps a game's auto state
#include "NanoJson.h"
#include "NanoKeepRule.h"     // Keep Running's list, and what a launch means for a parked app
#include "NanoLaunch.h"       // readLaunchFileId
#include "NanoLaunchCommit.h"
#include "NanoLaunchGuard.h"  // launchIsGame: what a failed switch is called
#include "NanoLocaleCode.h"   // System Language, read as the menu reads it (S-17)
#include "NanoMenuRowRules.h"  // quickResumeOn, the rule NanoMenu reads too
#include "NanoMenuUtils.h"    // setLaunchRomPath, setLaunchGame
#include "NanoOrientToken.h"  // orienttoken::resolve (parity item 20)
#include "NanoPkgList.h"      // Dual-Stack Display's packages (CU-DUAL-PANEL-8)
#include "NanoPrompt.h"       // the notices' key and file (CU-CARD-FILES)
#include "NanoProvisionFile.h"  // a config rotation's settings (W40-D2e)
#include "NanoRaConfig.h"     // kRaConfigLock, the provisioning runs' lock
#include "NanoSearchEngines.h"  // nanosearch: the browser's search engine (CU-BROWSER)
#include "PanelTurn.h"        // programRotation: the turn as programs are given it
#include "Programs.h"         // the programs that are files on the games drive
#include "ShellGate.h"        // platformExecve
#include "SysSeams.h"         // requestAndWait: the switch's "next"
#include "display/Display.h"  // the docked keys (DISP-OUT)
#include "platform/seams/PerfMode.h"  // the performance mode's name (queueAgain)

extern char** environ;

namespace nanolinux {
namespace launcher {

namespace emudefs = android::nanoemudefs;
namespace njson = android::njson;

const char kRetroarchPackage[] = "com.retroarch.aarch64";
const char kGamePidKey[] = "sys.thimsy.game.pid";
const char kAppLaunchedKey[] = "sys.gammaos.nano.app_launched";
const char kForkSwitchEnv[] = "THIMSY_LAUNCH_FORK";
const char kLaunchVerb[] = "launch";
const char kLaunchJsonFile[] = "launch.json";
const char kParkedJsonFile[] = "parked.json";
// How often endParkedCopy looks at parked.json, only while a parked launch closes for the next one.
constexpr int kParkedPollMs = 50;
const char kAppendFile[] = "ra-append.cfg";
const char kPendingLaunchFile[] = "launch-pending.json";
const char kAutoconfigDir[] = "ra-autoconfig";
const char kSdlRotateVar[] = "THIMSY_SDL_ROTATE";
const char kQuickResumeKey[] = "persist.gammaos.nano.quick_resume";
const char kQrClosedKey[] = "persist.thimsy.qr.closed";
const char kLaunchAutosaveKey[] = "sys.thimsy.launch.autosave";
const char kRetroarchAutoStateKey[] = "persist.thimsy.retroarch.autostate";
const char kLaunchNextKindKey[] = "sys.thimsy.launch.next_kind";
// padd reads the same key (PADD-ROUTER, padd_settings.d/router.inc): one spelling (wave 3 merge).
const char* const kGameDefinitionKey = ::thimsy::padd::kGameDefinitionKey;

namespace {

constexpr const char kKeyPrefix[] = "sys.gammaos.nano.";
constexpr const char kLaunchAppKey[] = "sys.gammaos.nano.launch_app";
constexpr const char kLaunchedPkgKey[] = "sys.gammaos.nano.launched_pkg";   // an app's launch, not a game's
constexpr const char kLocaleKey[] = "persist.sys.locale";
constexpr const char kPanelRotationKey[] = "ro.thimsy.device.panel.rotation";
constexpr const char kSticksKey[] = "ro.thimsy.device.sticks";
// The marker prepareAutoconfig leaves once the shipped set is linked (the folder is on tmpfs).
constexpr const char kLinkedMarker[] = ".thimsy-linked";

// What Android's framework clears when it returns to Nano (nanoStopAppToHome), in its order.
constexpr const char* kClearedAtEnd[] = {
    "sys.gammaos.nano.launch_app",
    "sys.gammaos.nano.launch_intent",
    "sys.gammaos.nano.launch_core",
    "sys.gammaos.nano.launch_rom",
};

bool fail(std::string* error, const std::string& why) {
    if (error) *error = why;
    return false;
}

bool endsWith(const std::string& s, const char* suffix) {
    const size_t n = strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

bool startsWith(const std::string& s, const char* prefix) {
    const size_t n = strlen(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

std::string baseName(const std::string& p) {
    const size_t slash = p.rfind('/');
    return slash == std::string::npos ? p : p.substr(slash + 1);
}

std::string dirName(const std::string& p) {
    const size_t slash = p.rfind('/');
    if (slash == std::string::npos) return ".";
    if (slash == 0) return "/";
    return p.substr(0, slash);
}

// A file name without its last extension ("a.tar.gz" -> "a.tar"; ".hidden" stays).
std::string stemOf(const std::string& name) {
    const size_t dot = name.rfind('.');
    return dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

std::string upper(std::string s) {
    for (char& c : s)
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    return s;
}

std::string trimmed(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\n' || s[b] == '\r')) b++;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\n' || s[e - 1] == '\r')) e--;
    return s.substr(b, e - b);
}

// The link's target, "" when path is not a link or can't be read.
std::string readLink(const std::string& path) {
    char buf[PATH_MAX];
    const ssize_t n = readlink(path.c_str(), buf, sizeof buf - 1);
    return n > 0 ? std::string(buf, (size_t)n) : std::string();
}

// A small file's first 4 KiB; false when it can't be opened.
bool readHead(const std::string& path, std::string* out) {
    FILE* f = fopen(path.c_str(), "re");
    if (!f) return false;
    char buf[4096];
    const size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    out->assign(buf, n);
    return true;
}

// Each folder of path, made when missing (0755).
bool makeDirs(const std::string& path, std::string* error) {
    if (path.empty()) return fail(error, "no folder");
    size_t pos = 1;
    while (pos <= path.size()) {
        size_t slash = path.find('/', pos);
        if (slash == std::string::npos) slash = path.size();
        const std::string part = path.substr(0, slash);
        if (mkdir(part.c_str(), 0755) != 0 && errno != EEXIST) return fail(error, part + ": " + strerror(errno));
        pos = slash + 1;
    }
    struct stat st;
    if (stat(path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return fail(error, path + ": not a folder");
    return true;
}

// A small file's text, at most maxBytes (64 KiB); false when it cannot be read.
bool readSmallFile(const std::string& path, std::string* out, size_t maxBytes = 64u << 10) {
    out->clear();
    FILE* f = fopen(path.c_str(), "re");
    if (f == nullptr) return false;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0 && out->size() < maxBytes) out->append(buf, n);
    fclose(f);
    return true;
}

// The names of the folders in dir; none when it is not there.
std::vector<std::string> foldersIn(const std::string& dir) {
    std::vector<std::string> names;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            struct stat st;
            if (n != "." && n != ".." && stat((dir + "/" + n).c_str(), &st) == 0 && S_ISDIR(st.st_mode)) names.push_back(n);
        }
        closedir(d);
    }
    return names;
}

// RetroArch's main config is read whole (nanoprovision's limit is 16 MB too; a real one is ~100 KB).
constexpr size_t kMaxRetroarchConfig = 16u << 20;
// A file the image ships for a core's system folder (copySystemFiles); C-BIOS's largest is 32 KB.
constexpr size_t kMaxSystemFile = 16u << 20;
// nanoautostate::kMaxStates lines of a path each.
constexpr size_t kMaxAutoStatesFile = 4u << 20;

// path's last change ("<seconds>.<nanoseconds> <size>"), "" when it is not there.
std::string fileStamp(const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return std::string();
    return std::to_string((long long)st.st_mtim.tv_sec) + "." + std::to_string((long)st.st_mtim.tv_nsec) + " " +
           std::to_string((long long)st.st_size);
}

// text to path through a temporary file renamed over it, so a reader never sees half a file.
bool writeFileAtomic(const std::string& path, const std::string& text, std::string* error) {
    if (!makeDirs(dirName(path), error)) return false;
    const std::string tmp = path + ".tmp";
    // A new file always, never one through a link under this name. No launch can write in these folders
    // (/run/thimsy is root:nano); this holds should one ever become a game's (ROOT-ORDERS-8).
    unlink(tmp.c_str());
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) return fail(error, tmp + ": " + strerror(errno));
    size_t done = 0;
    while (done < text.size()) {
        const ssize_t n = write(fd, text.data() + done, text.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            const int e = errno;
            close(fd);
            unlink(tmp.c_str());
            return fail(error, tmp + ": " + strerror(e));
        }
        done += (size_t)n;
    }
    if (close(fd) != 0) {
        const int e = errno;
        unlink(tmp.c_str());
        return fail(error, tmp + ": " + strerror(e));
    }
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        const int e = errno;
        unlink(tmp.c_str());
        return fail(error, path + ": " + strerror(e));
    }
    return true;
}

std::string key(const controlkeys::LaunchRequest& h, const char* name) {
    auto it = h.keys.find(std::string(kKeyPrefix) + name);
    return it == h.keys.end() ? std::string() : it->second;
}

std::string getProp(const char* name) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(name, v, "");
    return v;
}

// The request from the handshake's keys, each read through `value` ("launch_app" and the rest).
nanoplat::LaunchRequest requestFrom(const std::function<std::string(const char*)>& value, const std::string& trigger) {
    nanoplat::LaunchRequest r;
    r.package = value("launch_app");
    r.core = value("launch_core");
    r.rom = value("launch_rom");
    // launch_game names the ROM of a launch that writes no launch_rom (a standalone's), never a
    // launch of its own: Android's framework keeps it after the launch for Recently Played and never
    // reads it to start one. With no app to start (RetroArch alone, the keys the last launch cleared)
    // a leftover launch_game is not this launch's ROM.
    if (r.rom.empty() && !r.package.empty()) r.rom = value("launch_game");
    r.system = value("launch_system");
    r.intent = value("launch_intent");
    r.trigger = trigger;
    r.kind = r.core.empty() ? nanoplat::LaunchRequest::Kind::Package : nanoplat::LaunchRequest::Kind::Core;
    return r;
}

std::string joined(const std::vector<std::string>& argv) {
    std::string out;
    for (const std::string& a : argv) {
        if (!out.empty()) out += ' ';
        out += a;
    }
    return out;
}

// ---- planFor's parts ----

// t is exactly one placeholder, "{name}".
bool solePlaceholder(const std::string& t, std::string* name) {
    if (t.size() < 3 || t.front() != '{' || t.back() != '}') return false;
    if (t.find('{', 1) != std::string::npos || t.find('}') != t.size() - 1) return false;
    *name = t.substr(1, t.size() - 2);
    return true;
}

// The placeholders left out with no game, or no core (Launcher.h planFor).
bool droppable(const std::string& name) {
    return startsWith(name, "file.") || name == "core.path" || name == "url";   // {url}: no page
}

bool usesPlaceholder(const emudefs::LinuxLaunch& e, const char* token) {
    for (const std::string& a : e.argv)
        if (a.find(token) != std::string::npos) return true;
    for (const EnvVar& v : e.env)
        if (v.second.find(token) != std::string::npos) return true;
    return e.cwd.find(token) != std::string::npos;
}

const char* hookName(emudefs::Hook h) {
    switch (h) {
        case emudefs::Hook::Linked: return "linked";
        case emudefs::Hook::None: return "none";
        case emudefs::Hook::Preload: break;
    }
    return "preload";
}

// A standalone's entry for a start with no content (Applications, parity item 19 Q6): "id": "app".
constexpr const char kAppEntryId[] = "app";

// A package's entry: with no content, its "app" entry when it has one (Applications' start of a
// standalone); else the one for the request's system, else the first with no systems of its own,
// else the first. An "app" entry is never taken for content: it has no {file.*} item.
const emudefs::LinuxLaunch* pickEntry(const emudefs::Definition& def, const std::string& system,
                                      const std::string& rom) {
    if (def.launch.empty()) return nullptr;
    if (rom.empty()) {
        for (const emudefs::LinuxLaunch& e : def.launch)
            if (e.id == kAppEntryId) return &e;
    }
    if (!system.empty()) {
        const std::string sys = lower(system);
        for (const emudefs::LinuxLaunch& e : def.launch)
            if (e.id != kAppEntryId && std::find(e.systems.begin(), e.systems.end(), sys) != e.systems.end())
                return &e;
    }
    for (const emudefs::LinuxLaunch& e : def.launch)
        if (e.id != kAppEntryId && e.systems.empty()) return &e;
    for (const emudefs::LinuxLaunch& e : def.launch)
        if (e.id != kAppEntryId) return &e;
    return &def.launch[0];
}

// RetroArch's BIOS folder: its definition's "retroarch" target, {card} the card in use, or the
// target's folder for no card (as the BIOS installer reads it, EmulatorPaths.cpp biosLayoutFor).
std::string systemDirectoryOf(const emudefs::Definition& def, const std::string& cardRoot) {
    for (const emudefs::BiosTarget& t : def.bios) {
        if (t.slot != "retroarch") continue;
        const std::string& tmpl = cardRoot.empty() && !t.noCardDir.empty() ? t.noCardDir : t.dir;
        std::map<std::string, std::string> vars;
        if (!cardRoot.empty()) vars["card"] = cardRoot;
        if (!def.configHome.empty()) vars["home"] = def.configHome;
        std::string out, why;
        return emudefs::expand(tmpl, vars, &out, &why) ? out : std::string();
    }
    return std::string();
}

// "/dev/input/event12 045e:028e X" -> 12; -1 when the value names no event node.
long eventNumber(const std::string& playerValue) {
    const size_t sp = playerValue.find(' ');
    const std::string node = baseName(playerValue.substr(0, sp));
    if (!startsWith(node, "event") || node.size() == 5 || node.size() > 15) return -1;
    long n = 0;
    for (size_t i = 5; i < node.size(); i++) {
        if (node[i] < '0' || node[i] > '9') return -1;
        n = n * 10 + (node[i] - '0');
    }
    return n;
}

// A value for RetroArch's config: no '"' (it ends the value) and no control character.
std::string cfgSafe(const std::string& v) {
    std::string out;
    for (unsigned char c : v)
        if (c != '"' && c >= 0x20 && c != 0x7f) out.push_back((char)c);
    return out;
}

void cfgLine(std::string* out, const std::string& key, const std::string& value) {
    *out += key + " = \"" + cfgSafe(value) + "\"\n";
}

// System Language's choices (NanoMenuStrings.cpp kLocaleInfo): language, region. The first entry
// of a language is its own region.
struct LocaleRow {
    const char* lang;
    const char* region;
};
constexpr LocaleRow kLocales[] = {
    {"en", "US"}, {"es", "ES"}, {"fr", "FR"}, {"de", "DE"}, {"it", "IT"}, {"pt", "BR"}, {"nl", "NL"}, {"ru", "RU"},
    {"ja", "JP"}, {"ko", "KR"}, {"zh", "CN"}, {"zh", "TW"}, {"ar", "SA"}, {"tr", "TR"}, {"pl", "PL"}, {"el", "GR"},
    {"he", "IL"}, {"th", "TH"}, {"da", "DK"}, {"fi", "FI"}, {"sv", "SE"}, {"nb", "NO"},
};

// The forked child, up to execve: async-signal-safe calls only (Nano has many threads).
[[noreturn]] void childExec(char* const* argv, char* const* envp, const char* cwd, int errFd, int maxFd) {
    setsid();
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, nullptr);
    struct sigaction dfl;
    memset(&dfl, 0, sizeof dfl);
    dfl.sa_handler = SIG_DFL;
    for (int s = 1; s < NSIG; s++) sigaction(s, &dfl, nullptr);  // SIGKILL, SIGSTOP and libc's own refuse
    for (int fd = 3; fd < maxFd; fd++) {
        if (fd != errFd) close(fd);
    }
    if (cwd && chdir(cwd) != 0) {
        int e = errno;
        ssize_t w = write(errFd, &e, sizeof e);
        (void)w;
        _exit(127);
    }
    // The platform's own start (OA-5), not through the shell gate, which refuses by default.
    nanolinux::shellgate::platformExecve(argv[0], argv, envp);
    int e = errno;
    ssize_t w = write(errFd, &e, sizeof e);
    (void)w;
    _exit(127);
}

// The highest descriptor the child closes before execve, taken before fork.
int closeLimit() {
    struct rlimit rl;
    if (getrlimit(RLIMIT_NOFILE, &rl) != 0 || rl.rlim_cur == RLIM_INFINITY || rl.rlim_cur > 65536) return 65536;
    return (int)rl.rlim_cur;
}

const std::vector<emudefs::Definition>& definitionsOf(const Options& options) {
    return options.definitions ? *options.definitions : emulatorDefinitions().defs;
}

// setParkedProvision's. Set once, before any launch.
std::function<void(const std::string&)> gParkedProvision;

// The launcher whose commit() is running on this thread, if any: the control keys call
// launchFromHandshake on the writing thread, inside the trigger's property_set.
thread_local const nanoplat::Launcher* tCommitting = nullptr;

class LinuxLauncherImpl : public LinuxLauncher {
 public:
    LinuxLauncherImpl(nanoplat::Display* display, Options options, Start start)
        : display_(display), options_(std::move(options)), start_(start) {}

    // Nano exits after every launch, handed over or forked (Launcher.h; REV4-1): nothing reads it.
    bool nanoExitsOnLaunch() const override { return true; }

    Start start() const override { return start_; }

    // As the firmware writes the handshake (platform/firmware/Launcher.cpp), then each key's full
    // value is noted beside what the store kept of it.
    void commit(const android::LaunchTuple& tuple) override {
        const nanoplat::Launcher* outer = tCommitting;
        tCommitting = this;
        for (const android::LaunchTuple::Write& w : tuple.writes) {
            switch (w.key) {
                case android::LaunchKey::RomPath:
                    android::setLaunchRomPath(w.value);
                    note("sys.gammaos.nano.launch_rom", w.value);
                    note("sys.gammaos.nano.launch_system", "");
                    note("sys.gammaos.nano.launch_game", "");
                    break;
                case android::LaunchKey::Game:
                    android::setLaunchGame(w.value, w.rom, w.core);
                    note("sys.gammaos.nano.launch_system", w.value);
                    note("sys.gammaos.nano.launch_game", w.rom);
                    break;
                default:
                    property_set(android::launchKeyProperty(w.key), w.value.c_str());
                    note(android::launchKeyProperty(w.key), w.value);
                    break;
            }
        }
        tCommitting = outer;
    }

    nanoplat::LaunchRequest requestFor(const controlkeys::LaunchRequest& handshake) const override {
        std::lock_guard<std::mutex> lock(mu_);
        return requestFrom(
                [&](const char* name) {
                    const std::string full = std::string(kKeyPrefix) + name;
                    const std::string stored = key(handshake, name);
                    auto it = written_.find(full);
                    return it != written_.end() && it->second.stored == stored ? it->second.full : stored;
                },
                handshake.trigger);
    }

    bool inCommit() const override { return tCommitting == this; }

    // Builds the launch from the definitions, checks it and queues it: startAndLeave() (or
    // startQueued()) starts it once Nano's menu has ended. From here on it survives Nano's own end.
    bool launch(const nanoplat::LaunchRequest& request, std::string* error) override {
        if (!queue(request, error)) return false;
        std::lock_guard<std::mutex> lock(mu_);
        if (start_ == Start::HandOff && queued_) {
            queued_->noted = true;
            writePending(*queued_);
        }
        return true;
    }

    bool queueAgain(const std::string& fromPid, std::string* error) override {
        const std::string path = pendingPath();
        std::string text;
        const bool there = readSmallFile(path, &text);
        dropPending();
        njson::Value v;
        if (!there || !njson::parse(text, &v) || v.getInt("version") != 1)
            return fail(error, "no launch is noted in " + path);
        if (std::to_string(v.getInt("pid")) != fromPid)
            return fail(error, "the launch noted in " + path + " is not of Nano " + fromPid);
        nanoplat::LaunchRequest request;
        request.kind = v.getString("core").empty() ? nanoplat::LaunchRequest::Kind::Package
                                                   : nanoplat::LaunchRequest::Kind::Core;
        request.package = v.getString("package");
        request.core = v.getString("core");
        request.rom = v.getString("rom");
        request.system = v.getString("system");
        request.intent = v.getString("intent");
        request.trigger = v.getString("trigger");
        // What the menu's exit path leaves behind (NanoMenu::threadLoop), which that Nano may not have reached.
        if (getProp(kAppLaunchedKey) != "1") property_set(kAppLaunchedKey, "1");
        property_set("sys.gammaos.nano.menu_active", "0");
        property_set("sys.gammaos.nano.drm_active", "0");
        namespace perf = nanoseam::perf;
        sendRequest(std::string("perf:") +
                    perf::modeName(perf::parseMode(getProp("persist.gammaos.performance_mode").c_str())));
        if (v.getBool("resume")) property_set(kLaunchResumeKey, "1");   // the first try took it
        if (!queue(request, error)) return false;
        std::lock_guard<std::mutex> lock(mu_);
        if (queued_) queued_->stateSettled = v.getBool("state_settled");
        return true;
    }

    // launch() without the note: a switch, whose end is the overlay's and the stage's, takes this too.
    bool queue(const nanoplat::LaunchRequest& request, std::string* error) {
        const PlanContext context = contextNow();   // may read the card's state: outside mu_
        std::unique_lock<std::mutex> lock(mu_);
        requested_ = true;
        programTrouble_.clear();
        if (pid_ > 0) return fail(error, "a game is already running (pid " + std::to_string(pid_) + ")");
        if (queued_) return fail(error, "a launch is already queued: " + joined(queued_->plan.argv));
        LaunchPlan plan;
        const std::vector<emudefs::Definition>& defs = definitionsOf(options_);
        if (!planFor(request, defs, context, &plan, error)) return false;
        // A program on the games drive is not in the system until the session has mounted it for the launch.
        // "nodrive" and "preparing" are left to the session: they may have passed by the time it is asked.
        const std::shared_ptr<const programs::Snapshot> here = programs::current();
        std::vector<std::string> words = plan.argv;
        words.push_back(plan.corePath);
        std::string why, id;
        if (here->refuses(words, &why, &id) && why != "nodrive" && why != "preparing") {
            programTrouble_ = "program:" + why + ":" + id;
            return fail(error, programTrouble_);
        }
        const std::string program = options_.definitionsRoot + plan.argv[0];
        if (!here->providing(plan.argv[0]) && access(program.c_str(), X_OK) != 0)
            return fail(error, program + ": " + strerror(errno));
        if (!plan.corePath.empty() && !here->providing(plan.corePath) &&
            access((options_.definitionsRoot + plan.corePath).c_str(), R_OK) != 0)
            return fail(error, "core " + plan.corePath + ": " + strerror(errno));
        // C-7d/launch: a playlist only to a core that opens it (the shared disc rule decides; Launcher.h).
        if (const emudefs::Definition* def = emudefs::byId(defs, plan.definition)) {
            for (const emudefs::LinuxLaunch& e : def->launch) {
                if (e.id != plan.entry) continue;
                if (!acceptsContent(*def, e, plan.core, plan.rom, options_.definitionsRoot))
                    ALOGW("launch: %s does not list %s's file type; started as asked", plan.definition.c_str(),
                          plan.rom.c_str());
                break;
            }
        }
        ALOGI("launch (%s %s, by %s) queued until Nano's menu has ended: %s", plan.definition.c_str(),
              plan.kind.c_str(), request.trigger.c_str(), joined(plan.argv).c_str());
        const std::string package = plan.package;
        queued_.reset(new Queued{request, std::move(plan)});
        queued_->resume = context.resumeLoad;
        lock.unlock();   // an observer of the key may run
        takePlanName(kLaunchedPkgKey, request.package, package);
        return true;
    }

    bool queued() const override {
        std::lock_guard<std::mutex> lock(mu_);
        return queued_ != nullptr;
    }

    bool startQueued(std::string* error) override {
        std::unique_ptr<Queued> q;
        bool requested = false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            q = std::move(queued_);
            requested = requested_;
            if (!q) requested_ = false;
        }
        if (error) error->clear();
        if (!q) {
            if (requested) clearHandshake();  // a launch was asked for and refused: it is over
            return false;
        }
        GameFacts facts;
        bool ok = prepareRun(*q, /*filesFree=*/true, &facts, error);
        pid_t started = -1;
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (ok) ok = startChild(*q, facts, error);
            if (ok) started = pid_;
            else requested_ = false;
        }
        if (started > 0) setGamePid(started);
        if (!ok) clearHandshake();
        return ok;
    }

    void settleParked() override {
        LaunchPlan plan;
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (!queued_ || queued_->filesFree || start_ == Start::Fork) return;
            plan = queued_->plan;
        }
        const bool free = endParkedCopy(plan);
        std::lock_guard<std::mutex> lock(mu_);
        if (queued_) queued_->filesFree = free;
    }

    Leave startAndLeave(int* pidOut, std::string* error) override {
        std::unique_ptr<Queued> q;
        bool requested = false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            q = std::move(queued_);
            requested = requested_;
            requested_ = false;
        }
        if (error) error->clear();
        Leave end = Leave::NoLaunch;
        pid_t started = -1;
        if (q) {
            const bool filesFree = start_ == Start::Fork || (q->filesFree ? *q->filesFree : endParkedCopy(q->plan));
            GameFacts facts;
            if (!prepareRun(*q, filesFree, &facts, error)) {
                end = Leave::NotStarted;
            } else if (start_ == Start::Fork) {
                std::lock_guard<std::mutex> lock(mu_);
                if (startChild(*q, facts, error)) {
                    end = Leave::Started;
                    started = pid_;
                    pid_ = -1;  // left running: Nano exits, and the session watches it
                } else {
                    end = Leave::NotStarted;
                }
            } else {
                end = handOff(*q, facts, error) ? Leave::HandedOff : Leave::NotStarted;
            }
        } else if (requested) {
            end = Leave::NotStarted;  // asked for and refused
        }
        if (started > 0) {
            setGamePid(started);
            ALOGI("pid %d left running: Nano exits, thimsy-session watches it (%s)", (int)started, kGamePidKey);
        }
        if (end == Leave::NotStarted) dropPending();   // refused is refused, also for the next Nano
        if (end == Leave::NotStarted && start_ == Start::HandOff) reportNotStarted();
        if (end != Leave::NoLaunch) clearHandshake();
        if (pidOut) *pidOut = started;
        return end;
    }

    bool switchFromHandshake(std::string* error, bool parkOld) override {
        // Build the request from committed keys, recovering full values commit() wrote.
        controlkeys::LaunchRequest handshake;
        handshake.trigger = "overlay-switch";
        for (const char* k : {"launch_app", "launch_core", "launch_rom", "launch_game", "launch_system",
                              "launch_intent"}) {
            handshake.keys[std::string(kKeyPrefix) + k] = getProp((std::string(kKeyPrefix) + k).c_str());
        }
        // The overlay names a RetroArch game's core only in launch_game_core (setLaunchGame): Android's
        // start hands it over in its intent, and nothing there reads launch_core for such a launch.
        std::string& core = handshake.keys[std::string(kKeyPrefix) + "launch_core"];
        if (core.empty() && handshake.keys[std::string(kKeyPrefix) + "launch_app"] == kRetroarchPackage)
            core = getProp((std::string(kKeyPrefix) + "launch_game_core").c_str());
        // What the session calls it if it does not start: Nano's rule, not the session's (MIT; I5).
        property_set(kLaunchNextKindKey, nanolaunchguard::launchIsGame(fullValue("launch_app"), fullValue("launch_game"))
                                             ? "game" : "app");
        const nanoplat::LaunchRequest request = requestFor(handshake);
        std::string why;
        if (!queue(request, &why)) {
            if (!parkOld) stageClose();
            return fail(error, why);
        }
        std::unique_ptr<Queued> q;
        {
            std::lock_guard<std::mutex> lock(mu_);
            q = std::move(queued_);
            requested_ = false;
        }
        const bool filesFree = q && endParkedCopy(q->plan);
        GameFacts facts;
        if (!q || !prepareRun(*q, filesFree, &facts, &why)) {
            if (!parkOld) stageClose();
            return fail(error, why.empty() ? "no launch queued" : why);
        }
        const std::string path = options_.runDir + "/" + kLaunchJsonFile;
        if (!writeFileAtomic(path, launchJson(q->plan, facts, gameVariables(facts, sdlMappingPath())), &why)) {
            if (!parkOld) stageClose();
            return fail(error, why);
        }
        if (!requestNextAndWait(parkOld ? "next:park" : "next", &why)) {
            if (!parkOld) stageClose();
            return fail(error, why);
        }
        // Nothing clears launch_app after a switch, as the home's hand-off does.
        takePlanName(kLaunchAppKey, q->request.package, q->plan.package);
        ALOGI("switch: %s (%s) %s", q->plan.definition.c_str(), q->plan.kind.c_str(),
              parkOld ? "starts once the kept app is parked" : "started as the next game");
        return true;
    }

    bool childRunning() const override {
        std::lock_guard<std::mutex> lock(mu_);
        return pid_ > 0;
    }

    std::optional<nanoplat::ChildExit> pollChild() override {
        nanoplat::ChildExit e;
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (pid_ <= 0) return std::nullopt;
            int status = 0;
            const pid_t r = waitpid(pid_, &status, WNOHANG);
            if (r == 0 || (r < 0 && errno == EINTR)) return std::nullopt;
            e.pid = pid_;
            if (r < 0) {
                ALOGW("waitpid %d: %s; taken as ended", (int)pid_, strerror(errno));
                e.status = -1;
            } else if (WIFSIGNALED(status)) {
                e.signaled = true;
                e.status = WTERMSIG(status);
            } else {
                e.status = WEXITSTATUS(status);
            }
            ALOGI("pid %d ended: %s %d", (int)pid_, e.signaled ? "signal" : "status", e.status);
            pid_ = -1;
            requested_ = false;
        }
        if (getProp(kGamePidKey) == std::to_string(e.pid)) property_set(kGamePidKey, "");
        clearHandshake();
        return e;
    }

    void requestChildQuit() override {
        std::lock_guard<std::mutex> lock(mu_);
        if (pid_ <= 0) return;
        // The start returned after execve, so the child's setsid has made its group.
        if (kill(-pid_, SIGTERM) != 0 && errno == ESRCH) kill(pid_, SIGTERM);
        ALOGI("SIGTERM to process group %d", (int)pid_);
    }

    // The session's view of the game (sys.thimsy.game.pid and .definition), not pid_: Nano exits at
    // every launch and the overlay is another process (REV4-1).
    std::set<std::string> runningEmulators() const override {
        std::set<std::string> out =
            runningEmulatorsAt("/proc", getProp(kGamePidKey), options_, getProp(kGameDefinitionKey));
        std::string parked;
        readSmallFile(options_.runDir + "/" + kParkedJsonFile, &parked);
        const std::set<std::string> behind = parkedEmulators(parked, options_);
        out.insert(behind.begin(), behind.end());
        return out;
    }

    nanoplat::RetroArchFiles retroarchFiles() const override { return retroarchFilesFor(options_); }

 private:
    struct Queued {
        nanoplat::LaunchRequest request;
        LaunchPlan plan;
        std::optional<bool> filesFree = std::nullopt;   // endParkedCopy's answer, once settleParked has it
        bool resume = false;         // the boot's Quick Resume launch (kLaunchResumeKey, cleared by now)
        bool stateSettled = false;   // settleQuickResumeState has run for this launch
        bool noted = false;          // it is in kPendingLaunchFile
    };
    struct Written {
        std::string full;    // the value commit() wrote
        std::string stored;  // what the store held right after
    };

    PlanContext contextNow() const {
        PlanContext c;
        c.appendPath = options_.runDir + "/" + kAppendFile;
        c.cardRoot = emulatorCard().path;
        c.facts = options_.facts ? *options_.facts : deviceFacts();
        if (!options_.intentFile.empty()) c.intentFile = options_.intentFile;
        // Quick Resume (parity-07): the toggle and the Cap, as NanoMenu's mQuickResumeEnabled;
        // the one-shot resume flag, read and cleared so only this launch auto-loads; and the
        // graceful-close record cleared at every launch, so it always belongs to the last game.
        android::menurows::RowCaps caps;
        caps.quickResume = options_.quickResumeCap ? options_.quickResumeCap()
                                                   : nanoplat::get().has(nanoplat::Cap::QuickResume);
        c.quickResume = android::menurows::quickResumeOn(property_get_bool(kQuickResumeKey, true), caps);
        c.resumeLoad = getProp(kLaunchResumeKey) == "1";
        if (c.resumeLoad) property_set(kLaunchResumeKey, "");
        if (android::nanoautostate::resumeAllowed(getProp(kQrClosedKey))) noteSavedState();
        property_set(kQrClosedKey, "");
        c.searchEngine = getProp("persist.gammaos.nano.search_engine");
        return c;
    }

    nanoplat::Volumes::EmulatorCard emulatorCard() const {
        nanoplat::Volumes::EmulatorCard card;
        if (options_.cardRoot) {
            card.path = options_.cardRoot();
            return card;
        }
        nanoplat::Platform& platform = nanoplat::get();
        return platform.volumes ? platform.volumes->emulatorCard() : card;
    }

    // The emulator's saves on the card and its folders linked there (CU-CARD-FILES), told to the program in
    // THIMSY_CARD_FILES. A few file system calls when nothing is to do. With filesFree false nothing is moved.
    void settleCardFiles(LaunchPlan* plan, bool filesFree) const {
        const std::vector<emudefs::Definition>& defs = definitionsOf(options_);
        const emudefs::Definition* def = emudefs::byId(defs, plan->definition);
        // One RetroArch and one settings folder, whichever core a definition of its own names.
        if (def && def->cardFolder.empty() && plan->retroarch) def = emudefs::libretroFrontend(defs);
        if (!def || def->cardFolder.empty()) return;
        cardfiles::Options o = options_.cardFiles;
        if (!o.card) o.card = [this] { return emulatorCard(); };
        if (!o.notice) o.notice = [this](const std::string& key, const std::string& arg) { showNotice(key, arg); };
        const cardfiles::Emulator e = cardFilesOf(*def, o.storageDir);
        const std::string folder = filesFree ? cardfiles::settle(e, o) : cardfiles::current(e, o);
        if (!folder.empty()) plan->env.emplace_back(cardfiles::kFolderVar, folder);
    }

    // A notice of Nano's own prompt codec (NanoPrompt.h), which the home shows when it comes back: written here
    // and not by the session, whose one request key the launch itself is about to take.
    void showNotice(const std::string& key, const std::string& arg) const {
        const long long gen = atoll(getProp(android::nanoprompt::kToastProp).c_str()) + 1;   // "<gen>" or "<gen>|hide"
        njson::Value v = njson::Value::makeObject();
        v.set("v") = njson::Value::makeNumber(1);
        v.set("gen") = njson::Value::makeNumber((double)gen);
        v.set("kind") = njson::Value::makeString("notice");
        v.set("key") = njson::Value::makeString(key);
        v.set("arg") = njson::Value::makeString(arg);
        v.set("duration_ms") = njson::Value::makeNumber(10000);
        std::string why;
        if (!writeFileAtomic(options_.toastFile, njson::serialize(v, true) + "\n", &why))
            ALOGW("the notice %s: %s", key.c_str(), why.c_str());
        else
            property_set(android::nanoprompt::kToastProp, std::to_string(gen).c_str());
    }

    std::string sdlMappingPath() const { return options_.inputDir + "/" + thimsy::padd::kSdlMappingFile; }

    // ---- The launch noted for the Nano after a crash (kPendingLaunchFile) ----

    std::string pendingPath() const { return options_.runDir + "/" + kPendingLaunchFile; }

    void writePending(const Queued& q) const {
        struct timespec ts = {};
        clock_gettime(CLOCK_BOOTTIME, &ts);   // the session's clock for it (core/launch_again.rs)
        njson::Value v = njson::Value::makeObject();
        v.set("version") = njson::Value::makeNumber(1);
        v.set("pid") = njson::Value::makeNumber(getpid());
        v.set("queued_ms") = njson::Value::makeNumber((double)ts.tv_sec * 1000 + (double)(ts.tv_nsec / 1000000));
        v.set("package") = njson::Value::makeString(q.request.package);
        v.set("core") = njson::Value::makeString(q.request.core);
        v.set("rom") = njson::Value::makeString(q.request.rom);
        v.set("system") = njson::Value::makeString(q.request.system);
        v.set("intent") = njson::Value::makeString(q.request.intent);
        v.set("trigger") = njson::Value::makeString(q.request.trigger);
        v.set("resume") = njson::Value::makeBool(q.resume);
        v.set("state_settled") = njson::Value::makeBool(q.stateSettled);
        std::string error;
        if (!writeFileAtomic(pendingPath(), njson::serialize(v, true) + "\n", &error))
            ALOGW("the launch is not noted (%s): a crash before the hand-off would lose it", error.c_str());
    }

    void dropPending() const { unlink(pendingPath().c_str()); }

    // What every start needs, outside mu_: the facts read now, a config rotation's settings (W40-D2e),
    // and for RetroArch the append config and its autoconfig folder (RA-PADS, P-56). filesFree: no parked
    // copy of the app has its settings open (endParkedCopy); with one, the config rotation is left as it is,
    // since that program would write its own over it.
    bool prepareRun(Queued& q, bool filesFree, GameFacts* facts, std::string* error) {
        *facts = gameFactsNow();
        // parity-07: whether a power off in this launch saves it for Quick Resume (thimsy-session asks).
        property_set(kLaunchAutosaveKey, q.plan.retroarch && q.plan.quickResume ? "1" : "0");
        facts->orientToken = orientTokenFor(q.plan.package, q.plan.kind == "app" || q.plan.rom.empty());
        if (!q.plan.rotationValues.empty() && filesFree) {
            std::string why;
            const std::string lock = options_.provisionLock.empty() ? std::string(android::nanora::kRaConfigLock)
                                                                    : options_.provisionLock;
            if (!applyRotationSettings(q.plan, launchRotation(*facts), lock, &why))
                ALOGW("rotation settings for %s: %s; the picture may be turned wrong", q.plan.definition.c_str(),
                      why.c_str());
        }
        // An emulator that starts in its own settings folder (the sample a user copies from
        // mods/emulators/README.md): before its first game there is none, and the session could not enter it.
        if (q.plan.cwdIsHome) {
            std::string why;
            if (!makeDirs(q.plan.cwd, &why))
                ALOGW("%s's settings folder, which it starts in: %s", q.plan.definition.c_str(), why.c_str());
        }
        settleCardFiles(&q.plan, filesFree);
        if (!q.plan.retroarch) return true;
        std::string cfg;
        facts->userAutoState = keepUserAutoState(q.plan, &cfg);
        // Once per launch: a second run would take the state this launch loads for one a launch had already.
        if (!q.stateSettled) {
            settleQuickResumeState(q.plan, facts->userAutoState, cfg);
            q.stateSettled = true;
            if (q.noted) writePending(q);
        }
        std::string why;
        // RetroArch in its own menu (CU-ARCD-RA-MENU) may load any core: each core's files then.
        const std::vector<std::string> cores =
                q.plan.core.empty() ? foldersIn(options_.shippedSystemDir) : std::vector<std::string>{q.plan.core};
        for (const std::string& core : cores) {
            if (!q.plan.systemDirectory.empty() &&
                !copySystemFiles(options_.shippedSystemDir + "/" + core, q.plan.systemDirectory, &why))
                ALOGW("%s's own system files: %s; its games may not start", core.c_str(), why.c_str());
        }
        const std::string autoconfig = options_.runDir + "/" + kAutoconfigDir;
        if (!prepareAutoconfig(autoconfig, options_.shippedAutoconfigDir,
                               options_.inputDir + "/" + thimsy::padd::kRetroarchAutoconfigDir, &why))
            ALOGW("RetroArch's autoconfig folder: %s; pads use RetroArch's defaults", why.c_str());
        std::string append = retroarchAppend(q.plan, *facts, autoconfig);
        append += retroarchOldHomeFolders(cfg, append);
        return writeFileAtomic(options_.runDir + "/" + kAppendFile, append, error);
    }

    // The user's own savestate_auto_save and _load for this launch, and the record the next launch reads
    // them back with (CU-GROUP-PARITY-A-2): one small file read and one key, once a RetroArch launch.
    // *cfgText: the settings file it read.
    AutoState keepUserAutoState(const LaunchPlan& plan, std::string* cfgText) const {
        namespace autostate = android::nanoautostate;
        const std::string cfg = plan.configMain.empty() ? options_.retroarchConfig : plan.configMain;
        readSmallFile(cfg, cfgText, kMaxRetroarchConfig);   // no file yet: RetroArch's defaults, both off
        const std::string stamp = fileStamp(cfg);
        const AutoState user = autostate::userAutoState(
            autostate::autoStateIn(*cfgText), stamp, autostate::parseAutoStateRecord(getProp(kRetroarchAutoStateKey)));
        autostate::AutoStateRecord next;
        next.present = true;
        next.user = user;
        next.appended = autostate::appendedAutoState(user, plan.resumeLoad);
        next.stamp = stamp;
        const std::string value = autostate::autoStateRecordText(next);
        if (getProp(kRetroarchAutoStateKey) != value && property_set(kRetroarchAutoStateKey, value.c_str()) != 0)
            ALOGW("%s could not be kept; RetroArch's own Auto Save and Auto Load may read as Quick Resume's",
                  kRetroarchAutoStateKey);
        return user;
    }

    // ---- The auto states Quick Resume made (NanoAutoState.h; CU-AUTOSAVE-OFF-4) ----

    android::nanoautostate::QuickResumeStates readQuickResumeStates() const {
        std::string text;
        readSmallFile(options_.autoStatesFile, &text, kMaxAutoStatesFile);
        return android::nanoautostate::quickResumeStatesIn(text);
    }
    void writeQuickResumeStates(const android::nanoautostate::QuickResumeStates& states) const {
        std::string error;
        if (!writeFileAtomic(options_.autoStatesFile, android::nanoautostate::quickResumeStatesText(states), &error))
            ALOGW("Quick Resume's states: %s; one may load again by RetroArch's Auto Load State", error.c_str());
    }

    // The session recorded that the last power off saved the game: the state there now is Quick Resume's.
    // Once after such a boot, before RetroArch runs again.
    void noteSavedState() const {
        android::nanoautostate::QuickResumeStates states = readQuickResumeStates();
        if (states.pending.empty()) return;
        android::nanoautostate::noteSaved(&states, fileStamp(states.pending));
        writeQuickResumeStates(states);
    }

    // Whether an override of the user's turns Auto Load State on for this game: a core's, the content folder's
    // or the game's own file (config/<core>/<name>.cfg), which RetroArch reads over the append config. The
    // core's library name is not known here, so every core's folder counts: at worst a state that a launch has
    // loaded already is put aside. Read only where Quick Resume's state lies at the game (stateUseFor).
    bool overrideLoadsState(const LaunchPlan& plan, const std::string& cfgText) const {
        namespace autostate = android::nanoautostate;
        if (autostate::valueIn(cfgText, "auto_overrides_enable") == "false") return false;
        const nanoplat::RetroArchFiles files = retroarchFilesFor(options_);
        std::string dir = autostate::valueIn(cfgText, "rgui_config_directory");
        dir = dir.empty() || dir == "default" ? files.defaultConfigDir : files.raw(dir);
        DIR* d = opendir(dir.c_str());
        if (d == nullptr) return false;
        bool loads = false;
        while (dirent* e = loads ? nullptr : readdir(d)) {
            const std::string core = e->d_name;
            if (core[0] == '.') continue;
            for (const std::string& name : {core, baseName(dirName(plan.rom)), stemOf(baseName(plan.rom))}) {
                std::string text;
                if (!name.empty() && readSmallFile(dir + "/" + core + "/" + name + ".cfg", &text, kMaxRetroarchConfig) &&
                    autostate::autoStateIn(text).load)
                    loads = true;
            }
        }
        closedir(d);
        return loads;
    }

    // Before a RetroArch launch: a state Quick Resume made loads once, at the resume or by the user's Auto Load
    // State, and is put aside at the next launch that would load it again (stateUseFor); and where this game's
    // state would be is noted, with the file there now. cfgText: retroarch.cfg. A core's or a game's own
    // override of the state folder is not read, nor a folder sorted by core (its library name is not known
    // here): such a state is not found, and stays where it is.
    void settleQuickResumeState(const LaunchPlan& plan, const AutoState& user, const std::string& cfgText) const {
        namespace autostate = android::nanoautostate;
        std::string path;
        if (!plan.rom.empty()) {
            android::nanodiscs::SaveDir dir;
            dir.sortByCore = false;   // RetroArch's default for states
            dir.defaultDir = retroarchDefaultDirFor(definitionsOf(options_), /*state=*/true);
            android::nanodiscs::readStateSettings(cfgText, &dir);
            path = android::nanodiscs::statePath(android::nanodiscs::saveFolder(dir, plan.rom), plan.rom);
        }
        autostate::QuickResumeStates states = readQuickResumeStates();
        const std::string before = autostate::quickResumeStatesText(states);
        const autostate::StateUse use =
            autostate::stateUseFor(states, user, plan.resumeLoad, path, fileStamp(path),
                                   [&] { return overrideLoadsState(plan, cfgText); });
        if (use == autostate::StateUse::Use) autostate::noteUsed(&states, path);
        if (use == autostate::StateUse::PutAside) {
            const std::string aside = autostate::asidePath(path);
            if (!aside.empty() && rename(path.c_str(), aside.c_str()) == 0) {
                rename((path + ".png").c_str(), (aside + ".png").c_str());   // its picture, when there is one
                autostate::forget(&states, path);
                ALOGI("Quick Resume's state is put aside: %s", aside.c_str());
            } else {
                ALOGW("%s could not be put aside (%s); Auto Load State loads it", path.c_str(), strerror(errno));
            }
        }
        states.pending = autostate::pendingFor(plan.quickResume, user, path);
        states.pendingStamp = states.pending.empty() ? std::string() : fileStamp(path);
        if (autostate::quickResumeStatesText(states) != before) writeQuickResumeStates(states);
    }

    void sendRequest(const std::string& verb) {
        if (options_.sessionRequest) {
            options_.sessionRequest(verb);
        } else {
            controlkeys::sessionRequest(verb);
        }
    }

    // The new game reads its settings as it starts, and a parked program has them in memory and writes them
    // as it closes. So a copy of the app that will make way for this launch (keeprule::parkedChoice, the
    // session's own rule) is closed first, by its ladder, and once it has ended the files Nano writes at a
    // launch (setParkedProvision), which it left alone while the program was there, are written. True when
    // the app's files are free: before prepareRun, whose rotation settings are such a file too. False when
    // a copy has them: it comes back as it is, the session does not answer, or it does not end in time. The
    // launch goes on all the same, and the session waits for the end itself. Blocks as closeForSwitch does:
    // the menu's thread has ended (settleParked), or a worker thread switches.
    bool endParkedCopy(const LaunchPlan& plan) {
        if (plan.package.empty()) return true;
        namespace keeprule = android::keeprule;
        using android::keeprule::kBackgroundPkgsKey;   // by its bare name: tools/nano-tree's key census reads it
        const std::string path = options_.runDir + "/" + kParkedJsonFile;
        int asked = 0;
        int askedMs = 0, waitedMs = 0;
        for (;;) {
            std::string text;
            readSmallFile(path, &text);
            const std::vector<ParkedLaunch> parked = parkedLaunches(text);
            const keeprule::ParkedChoice choice = keeprule::parkedChoice(parked, plan.package, plan.rom, plan.url);
            if (choice.use == keeprule::ParkedUse::Resume) return false;   // the same program goes on
            if (choice.use == keeprule::ParkedUse::Replace) {
                if (choice.n != asked) {
                    asked = choice.n;
                    askedMs = 0;
                    ALOGI("launch of %s: its parked launch %d is closed first", plan.package.c_str(), choice.n);
                    sendRequest(parkedCloseVerb(choice.n));
                } else if (askedMs >= options_.parkedAskWaitMs) {
                    ALOGW("launch of %s: the session did not close parked launch %d; its settings stay as they are",
                          plan.package.c_str(), choice.n);
                    return false;
                }
            } else if (!keeprule::parkedCloses(parked, plan.package)) {
                break;
            }
            if (waitedMs >= options_.parkedCloseWaitMs) {
                ALOGW("launch of %s: its parked launch still closes after %d ms; its settings stay as they are",
                      plan.package.c_str(), waitedMs);
                return false;
            }
            usleep(kParkedPollMs * 1000);
            askedMs += kParkedPollMs;
            waitedMs += kParkedPollMs;
        }
        // With nothing to wait for, the menu's own run wrote them, unless a parked copy was there then and
        // has ended since (memory pressure): only a package on the Keep Running list can have had one.
        if (waitedMs == 0 && !nanoPkgListHas(kBackgroundPkgsKey, plan.package)) return true;
        if (waitedMs > 0) ALOGI("launch of %s: its parked launch ended after %d ms", plan.package.c_str(), waitedMs);
        if (gParkedProvision) gParkedProvision(plan.package);
        return true;
    }

    // O1's hand-off: launch.json, then the session's request; Nano exits after this.
    bool handOff(const Queued& q, const GameFacts& facts, std::string* error) {
        const std::string path = options_.runDir + "/" + kLaunchJsonFile;
        if (!writeFileAtomic(path, launchJson(q.plan, facts, gameVariables(facts, sdlMappingPath())), error))
            return false;
        // KEEPRUN (parity item 19): the same request when this app is parked behind the home. The session
        // brings it back, closes it first, or waits for its end, by its own list at the request.
        sendRequest(kLaunchVerb);
        // Only now: until the session has the request the note is what a crash leaves it, and with the request
        // it no longer looks at the note.
        dropPending();
        ALOGI("launch (%s %s, by %s) handed to thimsy-session (%s%s): %s", q.plan.definition.c_str(),
              q.plan.kind.c_str(), q.request.trigger.c_str(), path.c_str(),
              onMonitor(facts) ? (", on " + facts.output).c_str() : "", joined(q.plan.argv).c_str());
        return true;
    }

    // A launch refused here ends Nano's menu like any other, and the home that starts next has nothing to
    // say it with: the session, which can write Nano's notices as root, leaves the launch_failed one.
    void reportNotStarted() {
        std::string trouble;
        {
            std::lock_guard<std::mutex> lock(mu_);
            trouble.swap(programTrouble_);
        }
        if (!trouble.empty()) {   // it says which program and why, which the session was not asked
            showNotice(android::nanoprompt::kLaunchFailedKey, trouble);
            return;
        }
        property_set(kLaunchNextKindKey, nanolaunchguard::launchIsGame(fullValue("launch_app"), fullValue("launch_game"))
                                             ? "game" : "app");
        const std::string verb = std::string(kLaunchVerb) + ":failed";
        if (options_.sessionRequest) options_.sessionRequest(verb);
        else controlkeys::sessionRequest(verb);
    }

    void stageClose() {
        if (options_.stageVerb) {
            options_.stageVerb("close");
        } else {
            gamepause::sendStageVerb(gamepause::stagePath(options_.stagePath), "close");
        }
    }

    // verb: "next", or "next:park" (Keep Running). True on "<seq>:ok".
    bool requestNextAndWait(const std::string& verb, std::string* error) {
        if (options_.sessionRequestAndWait) return options_.sessionRequestAndWait(verb, error);
        if (options_.sessionRequest) {
            options_.sessionRequest(verb);
            return true;  // test hook: no answer channel
        }
        // The one wait on the session's answers (SysSeams.h). The caller is a worker thread.
        std::string why;
        switch (sysseams::requestAndWait(verb, 5000, &why)) {
            case sysseams::Answer::Ok: return true;
            case sysseams::Answer::Error: return fail(error, why);
            case sysseams::Answer::Unanswered: break;
        }
        return fail(error, "no answer to " + verb);
    }

    // The Quick Menu keeps the running program's Screen Orientation under the package in launched_pkg, else
    // launch_app: the plan's name there, which the next launch reads (orientTokenFor). A key that no longer
    // holds what the launch asked for is another's. Outside mu_, as an observer may run.
    static void takePlanName(const char* key, const std::string& asked, const std::string& name) {
        if (!asked.empty() && asked != name && getProp(key) == asked) property_set(key, name.c_str());
    }

    // A handshake key's value now, whole where the store refused the path commit() wrote.
    std::string fullValue(const char* name) const {
        const std::string prop = std::string(kKeyPrefix) + name;
        const std::string stored = getProp(prop.c_str());
        std::lock_guard<std::mutex> lock(mu_);
        auto it = written_.find(prop);
        return it != written_.end() && it->second.stored == stored ? it->second.full : stored;
    }

    void note(const char* name, const std::string& full) {
        const std::string stored = getProp(name);
        std::lock_guard<std::mutex> lock(mu_);
        written_[name] = Written{full, stored};
    }

    // The session's view of the game (Launcher.h): outside mu_, as an observer may run.
    static void setGamePid(pid_t pid) { property_set(kGamePidKey, std::to_string(pid).c_str()); }

    // The launch is over: the keys the framework clears when it returns to Nano.
    void clearHandshake() {
        for (const char* k : kClearedAtEnd) {
            property_set(k, "");
            std::lock_guard<std::mutex> lock(mu_);
            written_.erase(k);
        }
        ALOGI("launch over: launch_app, launch_intent, launch_core and launch_rom cleared");
    }

    // The test switch's start: the hand-off of the panel and the fork, under mu_.
    bool startChild(const Queued& q, const GameFacts& facts, std::string* error) {
        // Everything the child needs, made before fork: it may not allocate.
        std::vector<std::string> argv = q.plan.argv;
        std::vector<char*> av;
        for (std::string& a : argv) av.push_back(&a[0]);
        av.push_back(nullptr);
        std::vector<std::string> env =
                gameEnvironment(environ, mergeVariables(q.plan.env, gameVariables(facts, sdlMappingPath())));
        std::vector<char*> ev;
        for (std::string& e : env) ev.push_back(&e[0]);
        ev.push_back(nullptr);
        const std::string cwd = q.plan.cwd;
        const int maxFd = closeLimit();
        int pipeFds[2];
        if (pipe2(pipeFds, O_CLOEXEC) != 0) return fail(error, std::string("pipe2: ") + strerror(errno));

        // Usually false: threadLoop's exit path has already stopped the display (drmStop), and
        // releaseForChild says so itself; nothing is taken back after a failure then.
        const bool released = display_ != nullptr && display_->releaseForChild();
        ALOGI("launch (%s, by %s): %s", q.plan.definition.c_str(), q.request.trigger.c_str(), joined(argv).c_str());
        const pid_t pid = fork();
        if (pid == 0) childExec(av.data(), ev.data(), cwd.empty() ? nullptr : cwd.c_str(), pipeFds[1], maxFd);
        const int forkErr = errno;
        close(pipeFds[1]);
        if (pid < 0) {
            close(pipeFds[0]);
            if (released) display_->reacquire();
            return fail(error, std::string("fork: ") + strerror(forkErr));
        }
        // EOF: execve worked (the pipe closed on exec). An int: chdir's or execve's errno.
        int childErr = 0;
        ssize_t n;
        do {
            n = read(pipeFds[0], &childErr, sizeof childErr);
        } while (n < 0 && errno == EINTR);
        close(pipeFds[0]);
        if (n == (ssize_t)sizeof childErr) {
            int status = 0;
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            if (released) display_->reacquire();
            return fail(error, "execve " + argv[0] + ": " + strerror(childErr));
        }
        pid_ = pid;
        ALOGI("launched pid %d", (int)pid);
        return true;
    }

    nanoplat::Display* const display_;
    const Options options_;
    const Start start_;
    mutable std::mutex mu_;
    pid_t pid_ = -1;                       // the child not yet reported by pollChild, or -1
    std::unique_ptr<Queued> queued_;       // launch() accepted it; a start takes it
    bool requested_ = false;               // launch() was called and the launch is not over
    std::string programTrouble_;           // "program:<why>:<id>": the last launch asked for was refused for it
    std::map<std::string, Written> written_;  // by property name
};

}  // namespace

// ---- The game's environment ----

GameFacts gameFactsNow() {
    GameFacts f;
    f.locale = getProp(kLocaleKey);
    const std::string output = trimmed(getProp(display::kOutputKey));
    if (!output.empty() && output != display::kPanelOutput) {
        if (getProp(display::kDockedKey) == "1") {
            f.docked = true;
            f.output = output;
        } else if (trimmed(getProp(display::kMainNowKey)) == display::kMainMonitor) {
            // Dual Screen, the monitor the main screen: the session never calls that docked, but it
            // leases the game this connector, so the launch is the monitor's (no turn, its unplug
            // watched), not the built-in panel's.
            f.dualMonitor = true;
            f.output = output;
        }
    }
    if (!f.docked && !f.dualMonitor &&
        trimmed(getProp(display::kMainNowKey)) == display::kMainPanel &&
        trimmed(getProp(display::kMainKeptKey)) != display::kMainPanel) {
        // A Main Screen trial is still open (the panel is main now, but was never kept): the
        // session does not keep it for a launch -- Nano, which asks Keep This Main Screen?, has
        // gone -- and leases the game the monitor, the second screen the trial names. The launch
        // is the monitor's, as above, not the panel's the trial would suggest.
        const std::string second = trimmed(getProp(display::kSecondKey));
        if (!second.empty() && second != display::kPanelOutput) {
            f.dualMonitor = true;
            f.output = second;
        }
    }
    const std::string rot = trimmed(getProp(kPanelRotationKey));
    if (rot == "90" || rot == "180" || rot == "270") f.panelRotation = atoi(rot.c_str());
    const std::string sticks = trimmed(getProp(kSticksKey));
    if (sticks == "0" || sticks == "1" || sticks == "2") f.sticks = sticks[0] - '0';
    f.accelTurn = atoi(trimmed(getProp(display::kAccelTurnKey)).c_str());   // Auto's turn (parity item 20)
    for (int n = 1; n <= kPlayers; n++)
        f.players.push_back(getProp((std::string(thimsy::padd::kPlayerKeyPrefix) + std::to_string(n)).c_str()));
    f.dualStack = nanoPkgListRead(kDualstackPkgsProp);
    return f;
}

bool onMonitor(const GameFacts& facts) { return (facts.docked || facts.dualMonitor) && !facts.output.empty(); }

const std::vector<std::string>& imageLocales() {
    static const std::vector<std::string> kList = [] {
        std::vector<std::string> v;
        for (const LocaleRow& r : kLocales) v.push_back(std::string(r.lang) + "_" + r.region + ".UTF-8");
        return v;
    }();
    return kList;
}

std::string posixLocale(const std::string& androidLocale) {
    std::string value = trimmed(androidLocale);
    if (value.empty()) value = "en-US";   // Nano's default (nanoInitLocaleFromSystem)
    // The language Nano shows for it (NanoLocaleCode.h), so the game speaks the same one; its region is
    // the first one written (after a script, "zh-Hant-TW").
    std::string lang = android::nanolocale::i18nCodeForLocale(value);
    std::string region;
    if (lang == "zh-tw" || lang == "zh-cn") {
        region = upper(lang.substr(3));
        lang = "zh";
    } else {
        const std::vector<std::string> tags = android::nanolocale::subtags(value);
        for (size_t i = 1; i < tags.size() && region.empty(); i++)
            if (tags[i].size() == 2 || tags[i].size() == 3) region = upper(tags[i]);
    }
    const LocaleRow* own = nullptr;
    for (const LocaleRow& r : kLocales) {
        if (lang != r.lang) continue;
        if (!own) own = &r;
        if (region == r.region) return std::string(r.lang) + "_" + r.region + ".UTF-8";
    }
    return own ? std::string(own->lang) + "_" + own->region + ".UTF-8" : std::string();
}

std::vector<EnvVar> padVariables(const std::string& sdlMappings) {
    return {
        {"SDL_JOYSTICK_HIDAPI", "0"},
        {"SDL_JOYSTICK_DISABLE_UDEV", "1"},
        {"SDL_GAMECONTROLLER_USE_BUTTON_LABELS", "0"},
        {"SDL_GAMECONTROLLERCONFIG_FILE", sdlMappings},
    };
}

std::string playerDeviceName(int player) {
    if (player <= 1) {
        // kRetroarchAutoconfigFile is player 1's: its device's name.
        const std::string file = baseName(thimsy::padd::kRetroarchAutoconfigFile);
        return file.substr(0, file.size() - 4);
    }
    return thimsy::padd::kPlayerNamePrefix + std::to_string(player);
}

std::string sdlDeviceOrder(const std::vector<std::string>& players) {
    std::string order;
    for (const std::string& p : players) {
        const long n = eventNumber(p);
        if (n >= 0) order += (order.empty() ? "/dev/input/event" : ":/dev/input/event") + std::to_string(n);
    }
    return order;
}

std::vector<EnvVar> gameVariables(const GameFacts& facts, const std::string& sdlMappings) {
    std::vector<EnvVar> v = padVariables(sdlMappings);
    const std::string order = sdlDeviceOrder(facts.players);
    if (!order.empty()) v.emplace_back("SDL_JOYSTICK_DEVICE", order);
    if (facts.sticks >= 0) v.emplace_back("THIMSY_PAD_STICKS", std::to_string(facts.sticks));
    const std::string loc = posixLocale(facts.locale);
    if (!loc.empty()) {
        const std::string ll_rr = loc.substr(0, loc.find('.'));
        v.emplace_back("LANG", loc);
        v.emplace_back("LANGUAGE", ll_rr + ":" + ll_rr.substr(0, ll_rr.find('_')));
        v.emplace_back("LC_MESSAGES", loc);
    }
    if (onMonitor(facts)) v.emplace_back("THIMSY_OUTPUT", facts.output);
    return v;
}

std::vector<EnvVar> mergeVariables(const std::vector<EnvVar>& first, const std::vector<EnvVar>& then) {
    std::vector<EnvVar> out;
    auto put = [&out](const EnvVar& v) {
        for (EnvVar& o : out) {
            if (o.first == v.first) {
                o.second = v.second;
                return;
            }
        }
        out.push_back(v);
    };
    for (const EnvVar& v : first) put(v);
    for (const EnvVar& v : then) put(v);
    return out;
}

std::vector<std::string> gameEnvironment(char* const* base, const std::vector<EnvVar>& set) {
    std::vector<std::string> env;
    for (char* const* e = base; e && *e; ++e) {
        const std::string kv = *e;
        bool replaced = false;
        for (const EnvVar& s : set) {
            const std::string prefix = s.first + "=";
            if (kv.compare(0, prefix.size(), prefix) == 0) replaced = true;
        }
        if (!replaced) env.push_back(kv);
    }
    for (const EnvVar& s : set) env.push_back(s.first + "=" + s.second);
    return env;
}

std::vector<std::string> gameEnvironment(char* const* base, const std::string& sdlMappings) {
    return gameEnvironment(base, padVariables(sdlMappings));
}

std::string coreName(const std::string& corePath) {
    const size_t slash = corePath.rfind('/');
    std::string name = slash == std::string::npos ? corePath : corePath.substr(slash + 1);
    for (const char* suffix : {"_libretro_android.so", "_libretro.so", ".so"}) {
        if (endsWith(name, suffix)) {
            name.resize(name.size() - strlen(suffix));
            break;
        }
    }
    if (name.empty() || name[0] == '.') return "";
    return name;
}

// ---- The launch, from the definitions ----

// The page a browser launch opens (CU-BROWSER): the intent file's -d value, split as
// parseAmIntent splits it (tabs when present, else spaces), checked: http, https or about, at
// most 8 KB, no control characters. "" with *error when the file or the URL will not do; the URL
// is one argv argument, never a shell's.
std::string browserUrl(const std::string& intentFile, std::string* error) {
    FILE* f = fopen(intentFile.c_str(), "rb");
    if (!f) { *error = "the browser launch has no intent file (" + intentFile + ")"; return std::string(); }
    std::string text;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        text.append(buf, n);
        if (text.size() > 16384) break;
    }
    fclose(f);
    std::vector<std::string> tokens;
    const char sep = text.find('\t') != std::string::npos ? '\t' : ' ';
    for (size_t i = 0; i <= text.size();) {
        const size_t j = text.find(sep, i);
        tokens.push_back(text.substr(i, j == std::string::npos ? j : j - i));
        if (j == std::string::npos) break;
        i = j + 1;
    }
    std::string url;
    for (size_t i = 0; i + 1 < tokens.size(); i++)
        if (tokens[i] == "-d") url = tokens[i + 1];
    while (!url.empty() && (url.back() == '\n' || url.back() == '\r')) url.pop_back();
    const bool scheme = startsWith(url, "http://") || startsWith(url, "https://") ||
                        startsWith(url, "about:");
    bool control = false;
    for (unsigned char c : url) control = control || c < 0x20 || c == 0x7f;
    if (!scheme || url.size() > 8192 || control) {
        *error = "the browser launch's URL is refused (http, https or about, at most 8 KB, no controls)";
        return std::string();
    }
    return url;
}

bool planFor(const nanoplat::LaunchRequest& request, const std::vector<emudefs::Definition>& defs,
             const PlanContext& context, LaunchPlan* plan, std::string* error) {
    *plan = LaunchPlan();
    const emudefs::Definition* def = nullptr;
    const emudefs::LinuxLaunch* entry = nullptr;
    std::string core;
    if (request.kind == nanoplat::LaunchRequest::Kind::Core) {
        core = coreName(request.core);
        if (core.empty()) return fail(error, "no core in \"" + request.core + "\"");
        def = emudefs::libretroFrontend(defs);
        if (!def) return fail(error, "no emulator definition takes RetroArch's cores");
        for (const emudefs::LinuxLaunch& e : def->launch) {
            if (!e.core.empty() && e.core == core) {
                entry = &e;
                break;
            }
        }
        if (!entry) {
            for (const emudefs::LinuxLaunch& e : def->launch) {
                if (e.frontendLibretro) {
                    entry = &e;
                    break;
                }
            }
        }
    } else {
        // launch_app "": RetroArch, as Nano reads it (launched_pkg's default) and the framework starts it.
        if (request.package.empty() || request.package == kRetroarchPackage) {
            def = emudefs::libretroFrontend(defs);
            if (!def) def = emudefs::byPackage(defs, kRetroarchPackage);
        } else {
            def = emudefs::byPackage(defs, request.package);
        }
        if (!def || def->launch.empty())
            return fail(error, "no Linux emulator for package \"" + request.package + "\"");
        if (!emudefs::visibleOn(*def, context.facts))
            return fail(error, def->name + " is not shown on this device (" + request.package + ")");
        entry = pickEntry(*def, request.system, request.rom);
    }
    if (!entry) return fail(error, "the definition " + def->id + " has no launch.linux entry for this launch");

    std::map<std::string, std::string> vars;
    vars["append"] = context.appendPath;
    if (!context.cardRoot.empty()) vars["card"] = context.cardRoot;
    if (!def->configHome.empty()) vars["home"] = def->configHome;
    if (!def->configMain.empty()) vars["config"] = def->configMain;
    plan->configMain = def->configMain;
    if (!core.empty()) {
        const std::string file = emudefs::coreFileName(*entry, core);
        if (file.empty() || def->coreDir.empty())
            return fail(error, "the definition " + def->id + " names no core file for " + core);
        plan->corePath = def->coreDir + "/" + file;
        vars["core.path"] = plan->corePath;
    }
    if (def->browser && request.intent == "file") {
        std::string why;
        const std::string url = browserUrl(context.intentFile, &why);
        if (url.empty()) return fail(error, def->id + ": " + why);
        vars["url"] = url;
        plan->url = url;
        // A page goes to an entry that takes one: a user's browser may have an "app" entry for its own
        // start, or another first, and would open without the page.
        if (!usesPlaceholder(*entry, "{url}")) {
            for (const emudefs::LinuxLaunch& e : def->launch) {
                if (usesPlaceholder(e, "{url}")) {
                    entry = &e;
                    break;
                }
            }
        }
    }
    const std::string& rom = request.rom;
    if (!rom.empty()) {
        vars["file.path"] = rom;   // the path as committed: never a content URI (ffcbd5e1)
        vars["file.dir"] = dirName(rom);
        vars["file.name"] = baseName(rom);
        vars["file.stem"] = stemOf(baseName(rom));
        if (usesPlaceholder(*entry, "{file.content}")) {
            const std::string id = nanolaunch::readLaunchFileId(rom);
            if (id.empty()) return fail(error, "no game ID on the first line of " + rom);
            vars["file.content"] = id;
        }
    }

    bool lastWasOption = false;   // the token just added is a plain option of the template
    for (const std::string& t : entry->argv) {
        std::string name;
        if (solePlaceholder(t, &name) && droppable(name) && !vars.count(name)) {
            if (name == "core.path" && lastWasOption && !plan->argv.empty()) plan->argv.pop_back();
            lastWasOption = false;
            continue;
        }
        std::string v, why;
        if (!emudefs::expand(t, vars, &v, &why)) return fail(error, def->id + ": " + why);
        lastWasOption = !t.empty() && t[0] == '-' && t.find('{') == std::string::npos;
        plan->argv.push_back(v);
    }
    if (plan->argv.empty()) return fail(error, def->id + ": an empty argv");
    for (const EnvVar& e : entry->env) {
        std::string v, why;
        if (!emudefs::expand(e.second, vars, &v, &why)) return fail(error, def->id + ": " + e.first + ": " + why);
        plan->env.emplace_back(e.first, v);
    }
    // RetroArch turns its own picture: retroarchAppend writes video_rotation at every launch
    // (CU-W40-D2-4). So a retroarch-kind launch never asks anything else for a turn, whatever its
    // definition says: a rotation mode "hook" there would have the plane hook's copy turn the
    // picture a second time (CU-W40-D4-4 is for a port whose own SDL cannot be replaced).
    const bool isRetroarch = def->kind == emudefs::Kind::RetroArch;
    if (isRetroarch && entry->rotation.mode != "none")
        ALOGW("%s: rotation mode %s ignored: RetroArch turns its own picture (video_rotation)", def->id.c_str(),
              entry->rotation.mode.c_str());
    const std::string rotationMode = isRetroarch ? std::string("none") : entry->rotation.mode;
    if (!isRetroarch && !entry->rotation.values.empty()) {
        // W40-D2e: the emulator turns its own picture from its settings, so Thimsy's SDL must not
        // turn it again (the hook still reads the panel's rotation for its shader pass). With mode
        // sdl it is the other way round: SDL turns it, and the settings keep its own turn off.
        std::string why;
        if (!emudefs::expand(entry->rotation.file, vars, &plan->rotationFile, &why))
            return fail(error, def->id + ": rotation file: " + why);
        plan->rotationValues = entry->rotation.values;
        if (rotationMode == "config" && entry->sdl) plan->env.emplace_back(kSdlRotateVar, "0");
    }
    if (rotationMode == "hook" && entry->sdl) {
        // ORIENT D4d (CU-W40-D4-4): the plane hook turns this game's frames (the session's
        // THIMSY_TURN_COPY from launch.json's rotation_mode), so a Thimsy SDL that does get loaded
        // must not turn them as well.
        plan->env.emplace_back(kSdlRotateVar, "0");
    }
    if (!entry->cwd.empty()) {
        std::string why;
        if (!emudefs::expand(entry->cwd, vars, &plan->cwd, &why)) {
            if (!rom.empty() || entry->cwd.find("{file.") == std::string::npos)
                return fail(error, def->id + ": cwd: " + why);
            plan->cwd.clear();   // no game: the folder it would name is not there
        }
        plan->cwdIsHome = !plan->cwd.empty() && plan->cwd == def->configHome;
    }

    plan->definition = def->id;
    plan->userDefinition = def->origin == emudefs::Origin::User;
    plan->kind = emudefs::kindName(def->kind);
    // One name for one emulator, whatever the launch called it (another of its packages, or the id a button
    // action's Launch App has): padd's player limits, the app's settings from Applications and a parked copy
    // are all found by it.
    plan->package = request.package == kRetroarchPackage ? request.package : definitionId(def);
    plan->entry = entry->id;
    // An entry that names no hook gets the session's default for its kind (W40-D15c, CU-W40-D15-3).
    plan->hook = entry->hookStated ? hookName(entry->hook) : std::string();
    plan->display = entry->display == emudefs::Display::Wayland ? "wayland" : "kms";
    switch (entry->close.step) {
        case emudefs::CloseStep::RetroarchQuit:
            plan->close = "retroarch";
            break;
        case emudefs::CloseStep::Key:
            plan->close = "sigterm";   // the stage knows sigterm and retroarch (STAGE-2 sends the key)
            plan->closeKey = entry->close.key;
            break;
        case emudefs::CloseStep::Sigterm:
            plan->close = "sigterm";
            break;
    }
    plan->closeGraceMs = entry->close.graceMs;
    plan->closeClean = entry->close.clean;
    plan->firstFrameTimeoutS = entry->firstFrameTimeoutS;
    plan->exitKey = entry->exitKey;
    plan->rotationMode = rotationMode;
    plan->sdl = entry->sdl;
    plan->browser = def->browser;
    if (def->browser) {
        // The address bar searches Nano's engine and a new tab opens its home (CU-BROWSER).
        // cog-start turns Cog's output by THIMSY_PANEL_ROTATION, which the session passes every
        // game with the hook from launch.json's rotation (launchRotation: 0 on a monitor).
        const android::nanosearch::Engine& engine = android::nanosearch::engineFor(context.searchEngine.c_str());
        plan->env.emplace_back("THIMSY_SEARCH_URL", engine.query);
        plan->env.emplace_back("THIMSY_HOME_URL", engine.home);
    }
    plan->retroarch = isRetroarch;
    plan->quickResume = context.quickResume;
    plan->resumeLoad = context.resumeLoad;
    plan->rom = rom;
    plan->system = request.system;
    plan->core = core;
    if (plan->retroarch) plan->systemDirectory = systemDirectoryOf(*def, context.cardRoot);
    return true;
}

bool argvFor(const nanoplat::LaunchRequest& request, const Options& options, std::vector<std::string>* argv,
             std::string* error) {
    argv->clear();
    PlanContext context;
    context.appendPath = options.runDir + "/" + kAppendFile;
    if (options.cardRoot) context.cardRoot = options.cardRoot();
    context.facts = options.facts ? *options.facts : deviceFacts();
    char engine[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.nano.search_engine", engine, "");
    context.searchEngine = engine;
    LaunchPlan plan;
    if (!planFor(request, definitionsOf(options), context, &plan, error)) return false;
    *argv = plan.argv;
    return true;
}

cardfiles::Emulator cardFilesOf(const emudefs::Definition& def, const std::string& storageDir) {
    cardfiles::Emulator e;
    e.id = def.id;
    e.name = def.name;
    e.folder = def.cardFolder;
    const std::string storage = "/storage/";
    for (const emudefs::SharedFiles& f : def.shared) {
        cardfiles::Item item;
        item.local = f.local.compare(0, storage.size(), storage) == 0 ? storageDir + f.local.substr(storage.size() - 1)
                                                                      : f.local;
        item.card = f.card;
        item.pattern = f.pattern;
        item.link = f.link;
        item.whole = f.whole;
        e.items.push_back(item);
    }
    return e;
}

bool acceptsContent(const emudefs::Definition& def, const emudefs::LinuxLaunch& entry, const std::string& core,
                    const std::string& path, const std::string& root) {
    if (path.empty()) return true;
    const std::vector<std::string> exts =
            !entry.extensions.empty() ? entry.extensions : emudefs::extensionsFor(def, core, root);
    if (exts.empty()) return true;
    const std::string name = baseName(path);
    const size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0) return false;
    const std::string ext = lower(name.substr(dot));
    return std::find(exts.begin(), exts.end(), ext) != exts.end();
}

// ---- The files a launch writes ----

std::string retroarchAppend(const LaunchPlan& plan, const GameFacts& facts, const std::string& autoconfigDir) {
    std::string out =
            "# Thimsy Nano's settings for this launch only (LAUNCH-NANO; LIBRARY-FORMAT.md 4.17), read after\n"
            "# --config. Written again at every launch.\n";
    cfgLine(&out, "input_joypad_driver", "udev");
    cfgLine(&out, "input_autodetect_enable", "true");
    cfgLine(&out, "joypad_autoconfig_dir", autoconfigDir);
    if (!plan.systemDirectory.empty()) cfgLine(&out, "system_directory", plan.systemDirectory);
    // W40-D2b (CU-W40-D2-4): the keys the image's RetroArch relies on, every launch.
    // RetroArch's Auto Save State and Auto Load State are the user's own, off by default
    // (CU-AUTOSAVE-OFF-1); a Quick Resume launch alone loads for itself. Both keys at every launch, "false"
    // too, since config_save_on_exit may keep a value in retroarch.cfg: a kept auto load would load an older
    // state at a normal launch (LIBRARY-FORMAT.md 4.17). Quick Resume's own save is the session's `close
    // save` at a power off, which changes no setting.
    const AutoState autoState = android::nanoautostate::appendedAutoState(facts.userAutoState, plan.resumeLoad);
    cfgLine(&out, "savestate_auto_save", autoState.save ? "true" : "false");
    cfgLine(&out, "savestate_auto_load", autoState.load ? "true" : "false");
    cfgLine(&out, "stdin_cmd_enable", "true");
    cfgLine(&out, "video_driver", "gl");
    // The picture's turn. Where a display plane can do it the hook takes it from here and RetroArch draws an
    // upright screen; where none can, RetroArch turns its picture itself and leaves out what would lie on its
    // side: its widgets, messages and input overlays (gpl/patches/retroarch 0007, CU-TURN-5). It decides, not
    // this file, so the user's own settings for the three stand at every launch.
    cfgLine(&out, "video_rotation", std::to_string(launchRotation(facts) / 90));
    return out;
}

std::string retroarchOldHomeFolders(const std::string& cfgText, const std::string& append) {
    std::string out;
    size_t at = 0;
    while (at < cfgText.size()) {
        const size_t end = std::min(cfgText.find('\n', at), cfgText.size());
        const std::string line = cfgText.substr(at, end - at);
        at = end + 1;
        const size_t tilde = line.find("\"~/");
        const size_t eq = line.find('=');
        if (tilde == std::string::npos || eq == std::string::npos || eq > tilde) continue;
        const std::string key = trimmed(line.substr(0, eq));
        const std::string path = line.substr(tilde + 2, line.find('"', tilde + 1) - tilde - 2);
        // The image's folders and the drives' own. Under HOME=/storage none of the three names is a real folder:
        // a drive's is its volume id.
        bool old = false;
        for (const char* root : {"/usr/", "/run/", "/storage/"}) old = old || path.compare(0, strlen(root), root) == 0;
        if (!old || key.empty() || key[0] == '#') continue;
        if (!android::nanoautostate::valueIn(append, key).empty()) continue;
        cfgLine(&out, key, path);
    }
    return out;
}

int launchRotation(const GameFacts& facts) {
    if (onMonitor(facts)) return 0;   // a monitor is never turned
    return programRotation(
        android::orienttoken::gameTurn(facts.panelRotation, facts.orientToken, facts.accelTurn));
}

std::string orientTokenFor(const std::string& package, bool appLaunch) {
    android::orienttoken::Inputs in;
    in.nanoInFront = false;
    in.orientMode = getProp("persist.gammaos.nano.orient_mode");
    in.nanoSetting = getProp("persist.gammaos.nano.orientation");
    in.appLaunched = true;
    if (appLaunch) in.launchedPkg = package;
    else in.launchApp = package;
    const char* path = getenv("THIMSY_APP_ORIENT_FILE");
    std::string content;
    if (FILE* f = fopen(path && *path ? path : android::orienttoken::kAppOrientFile, "re")) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) content.append(buf, n);
        fclose(f);
    }
    const std::map<std::string, std::string> apps = android::orienttoken::parseApps(content);
    return android::orienttoken::resolve(in, [&apps](const std::string& pkg) {
        auto it = apps.find(pkg);
        return it == apps.end() ? std::string() : it->second;
    });
}

std::vector<njson::Value> rotationRules(const LaunchPlan& plan, int rotation) {
    std::vector<njson::Value> rules;
    const auto it = plan.rotationValues.find(rotation);
    if (it == plan.rotationValues.end()) return rules;
    // One rule a section, in the order the definition first names each.
    std::vector<std::string> order;
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> bySection;
    for (const emudefs::RotationSetting& s : it->second) {
        if (!bySection.count(s.section)) order.push_back(s.section);
        bySection[s.section].emplace_back(s.key, s.value);
    }
    for (const std::string& section : order)
        rules.push_back(android::nanoprovision::iniSetRule(section, bySection[section]));
    return rules;
}

bool applyRotationSettings(const LaunchPlan& plan, int rotation, const std::string& lockPath, std::string* error) {
    const std::vector<njson::Value> rules = rotationRules(plan, rotation);
    if (rules.empty()) return fail(error, "no settings for rotation " + std::to_string(rotation));
    if (plan.rotationFile.empty() || plan.rotationFile[0] != '/') return fail(error, "no settings file");
    if (!makeDirs(dirName(plan.rotationFile), error)) return false;
    bool locked = false;
    if (!android::nanoprovision::provisionFileLocked(lockPath, plan.rotationFile, rules, &locked)) {
        if (!locked) return fail(error, "the provisioning lock " + lockPath + " could not be taken");
        // The lock was held but a rule left the file as it was: reached through a link, not a plain
        // single-link file, changed under the write, or the write failed (NanoProvisionFile.h).
        return fail(error, plan.rotationFile + " could not be written");
    }
    ALOGI("rotation %d: %s's settings in %s", rotation, plan.definition.c_str(), plan.rotationFile.c_str());
    return true;
}

bool copySystemFiles(const std::string& from, const std::string& to, std::string* error) {
    DIR* d = opendir(from.c_str());
    if (d == nullptr) return errno == ENOENT || fail(error, from + ": " + strerror(errno));
    std::vector<std::string> names;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n != "." && n != "..") names.push_back(n);
    }
    closedir(d);
    bool ok = true;
    for (const std::string& n : names) {
        const std::string src = from + "/" + n, dst = to + "/" + n;
        struct stat st, there;
        std::string why, bytes;
        bool copied = true;
        if (stat(src.c_str(), &st) != 0) {
            copied = fail(&why, src + ": " + strerror(errno));
        } else if (S_ISDIR(st.st_mode)) {
            copied = copySystemFiles(src, dst, &why);
        } else if (lstat(dst.c_str(), &there) != 0) {
            if (errno != ENOENT)
                copied = fail(&why, dst + ": " + strerror(errno));
            else if (!readSmallFile(src, &bytes, kMaxSystemFile) || bytes.size() != (size_t)st.st_size)
                copied = fail(&why, src + ": could not be read whole");
            else if ((copied = writeFileAtomic(dst, bytes, &why)))
                ALOGI("system files: %s copied", dst.c_str());
        }
        if (!copied && ok) ok = fail(error, why);
    }
    return ok;
}

bool prepareAutoconfig(const std::string& dir, const std::string& shippedDir, const std::string& paddDir,
                       std::string* error) {
    const std::string udev = dir + "/udev";
    if (!makeDirs(udev, error)) return false;
    const std::string marker = udev + "/" + kLinkedMarker;
    if (access(marker.c_str(), F_OK) != 0) {
        size_t linked = 0;
        if (DIR* d = opendir(shippedDir.c_str())) {
            while (dirent* e = readdir(d)) {
                const std::string n = e->d_name;
                if (n.empty() || n[0] == '.' || !endsWith(n, ".cfg")) continue;
                const std::string link = udev + "/" + n;
                if (symlink((shippedDir + "/" + n).c_str(), link.c_str()) == 0 || errno == EEXIST) linked++;
            }
            closedir(d);
        }
        std::string why;
        if (!writeFileAtomic(marker, std::to_string(linked) + "\n", &why)) ALOGW("autoconfig: %s", why.c_str());
        ALOGI("autoconfig: %zu profile(s) of %s linked into %s", linked, shippedDir.c_str(), udev.c_str());
    }
    // The players' own profiles, which padd writes from the built-in pad's layout: linked again each time.
    for (int n = 1; n <= kPlayers; n++) {
        const std::string name = playerDeviceName(n) + ".cfg";
        const std::string link = udev + "/" + name;
        unlink(link.c_str());
        if (symlink((paddDir + "/" + name).c_str(), link.c_str()) != 0)
            ALOGW("autoconfig: %s: %s", link.c_str(), strerror(errno));
    }
    return true;
}

std::vector<ParkedLaunch> parkedLaunches(const std::string& parkedJson) {
    std::vector<ParkedLaunch> out;
    njson::Value list;
    if (parkedJson.empty() || !njson::parse(parkedJson, &list) || !list.isArray()) return out;
    for (const njson::Value& e : list.arr) {
        if (!e.isObject()) continue;
        const njson::Value* n = e.find("n");
        if (n == nullptr || !n->isNumber() || n->asInt() <= 0) continue;
        ParkedLaunch p;
        p.n = n->asInt();
        p.definition = e.getString("definition");
        p.package = e.getString("package");
        p.rom = e.getString("rom");
        p.closing = e.getBool("closing");
        out.push_back(p);
    }
    return out;
}

std::string parkedCloseVerb(int n) { return std::string(kLaunchVerb) + ":close:" + std::to_string(n); }

std::string launchJson(const LaunchPlan& plan, const GameFacts& facts, const std::vector<EnvVar>& variables) {
    njson::Value v = njson::Value::makeObject();
    v.set("version") = njson::Value::makeNumber(1);
    v.set("definition") = njson::Value::makeString(plan.definition);
    // Which of two files with this id: one of the user's that Nano refused still lies in the user's folder,
    // where the session looks first.
    v.set("definition_from") = njson::Value::makeString(plan.userDefinition ? "user" : "image");
    v.set("kind") = njson::Value::makeString(plan.kind);
    njson::Value argv = njson::Value::makeArray();
    for (const std::string& a : plan.argv) argv.arr.push_back(njson::Value::makeString(a));
    v.set("argv") = argv;
    njson::Value env = njson::Value::makeObject();
    for (const EnvVar& e : mergeVariables(plan.env, variables)) env.set(e.first) = njson::Value::makeString(e.second);
    v.set("env") = env;
    if (onMonitor(facts)) v.set("output") = njson::Value::makeString(facts.output);
    v.set("rotation") = njson::Value::makeNumber(launchRotation(facts));
    if (!plan.hook.empty()) v.set("hook") = njson::Value::makeString(plan.hook);
    v.set("display") = njson::Value::makeString(plan.display);
    if (!plan.cwd.empty()) v.set("cwd") = njson::Value::makeString(plan.cwd);
    if (!plan.rom.empty()) v.set("rom") = njson::Value::makeString(plan.rom);
    v.set("close") = njson::Value::makeString(plan.close);
    v.set("close_grace_ms") = njson::Value::makeNumber(plan.closeGraceMs);
    if (plan.closeClean) v.set("close_clean") = njson::Value::makeBool(true);
    v.set("first_frame_timeout_s") = njson::Value::makeNumber(plan.firstFrameTimeoutS);
    if (!plan.closeKey.empty()) v.set("close_key") = njson::Value::makeString(plan.closeKey);
    if (!plan.exitKey.empty()) v.set("exit_key") = njson::Value::makeString(plan.exitKey);
    v.set("rotation_mode") = njson::Value::makeString(plan.rotationMode);
    v.set("sdl_program") = njson::Value::makeString(plan.sdl ? "1" : "0");
    if (!plan.system.empty()) v.set("system") = njson::Value::makeString(plan.system);
    if (!plan.core.empty()) v.set("core") = njson::Value::makeString(plan.core);
    if (!plan.package.empty()) v.set("package") = njson::Value::makeString(plan.package);
    v.set("entry") = njson::Value::makeString(plan.entry);
    if (plan.browser) v.set("browser") = njson::Value::makeString("1");   // CU-BROWSER
    if (!plan.url.empty()) v.set("url") = njson::Value::makeString(plan.url);   // a parked browser makes way for it
    // Dual-Stack Display (DUAL-PANEL-c, CU-DUAL-PANEL-8): the session leases such a game both panels.
    if (!facts.docked && !plan.package.empty() &&
        std::find(facts.dualStack.begin(), facts.dualStack.end(), plan.package) != facts.dualStack.end())
        v.set("dual_stack") = njson::Value::makeString("1");
    return njson::serialize(v, true) + "\n";
}

// ---- Running emulators and RetroArch's files ----

std::string definitionId(const emudefs::Definition* def) {
    if (!def) return std::string();
    return def->packages.empty() ? "emu:" + def->id : def->packages[0];
}

std::string emulatorIdFor(const std::string& exePath, const Options& options) {
    std::string exe = exePath;
    if (endsWith(exe, " (deleted)")) exe.resize(exe.size() - strlen(" (deleted)"));
    if (exe.empty()) return "";
    if (!options.retroarch.empty()) {
        if (exe == options.retroarch) return kRetroarchPackage;
        char resolved[PATH_MAX];
        if (realpath(options.retroarch.c_str(), resolved) && exe == resolved) return kRetroarchPackage;
        if (baseName(exe) == baseName(options.retroarch)) return kRetroarchPackage;
    }
    for (const emudefs::Definition& d : definitionsOf(options)) {
        if (d.launch.empty() || d.launch[0].argv.empty()) continue;
        const std::string& program = d.launch[0].argv[0];
        char resolved[PATH_MAX];
        if (exe == program || (realpath(program.c_str(), resolved) && exe == resolved)) return definitionId(&d);
    }
    return "";
}

std::set<std::string> runningEmulatorsAt(const std::string& procRoot, const std::string& gamePid,
                                         const Options& options, const std::string& definition) {
    std::set<std::string> out;
    if (gamePid.empty() || gamePid.size() > 10 || gamePid.find_first_not_of("0123456789") != std::string::npos ||
        gamePid.find_first_not_of('0') == std::string::npos)
        return out;
    const std::string dir = procRoot + "/" + gamePid;
    std::string exe = readLink(dir + "/exe");
    if (exe.empty()) {
        // An executable Nano may not read (another user's game): its first argument. A zombie has
        // neither, and has stopped writing its settings.
        std::string cmd;
        if (!readHead(dir + "/cmdline", &cmd) || cmd.empty()) return out;
        exe = cmd.c_str();
    }
    // The session names the definition it started (a program run through a wrapper script is
    // not its own executable).
    if (!definition.empty()) {
        const emudefs::Definition* def = emudefs::byId(definitionsOf(options), definition);
        if (def) {
            out.insert(definitionId(def));
            return out;
        }
    }
    const std::string id = emulatorIdFor(exe, options);
    if (!id.empty()) out.insert(id);
    return out;
}

std::set<std::string> parkedEmulators(const std::string& parkedJson, const Options& options) {
    std::set<std::string> out;
    for (const ParkedLaunch& p : parkedLaunches(parkedJson)) {
        if (!p.package.empty()) out.insert(p.package);
        if (const emudefs::Definition* def = emudefs::byId(definitionsOf(options), p.definition))
            out.insert(definitionId(def));
    }
    return out;
}

nanoplat::RetroArchFiles retroarchFilesFor(const Options& options) {
    nanoplat::RetroArchFiles f;
    const std::string& cfg = options.retroarchConfig;
    const size_t slash = cfg.rfind('/');
    const std::string dir = slash == std::string::npos ? std::string(".") : cfg.substr(0, slash);
    f.defaultConfig = cfg;
    f.launchConfig = cfg;   // every launch passes it (RetroArch's definition's {config})
    f.defaultConfigDir = dir + "/config";
    struct stat st;
    f.ready = !cfg.empty() && stat(dir.empty() ? "/" : dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    std::string home = options.home;
    if (home.empty()) {
        const char* env = getenv("HOME");
        if (env && *env) home = env;
    }
    if (home.empty()) {
        const size_t at = cfg.find("/.config/");
        if (at != std::string::npos) home = cfg.substr(0, at);
    }
    while (home.size() > 1 && home.back() == '/') home.pop_back();
    f.raw = [home](const std::string& p) {
        if (home.empty() || p.empty() || p[0] != '~' || (p.size() > 1 && p[1] != '/')) return p;
        return home + p.substr(1);
    };
    return f;
}

nanoplat::LaunchRequest requestFromHandshake(const controlkeys::LaunchRequest& handshake) {
    return requestFrom([&](const char* name) { return key(handshake, name); }, handshake.trigger);
}

std::unique_ptr<LinuxLauncher> create(nanoplat::Display* display, const Options& options) {
    Start start = options.start;
    if (start == Start::Auto) {
        const char* sw = getenv(kForkSwitchEnv);
        start = sw && strcmp(sw, "1") == 0 ? Start::Fork : Start::HandOff;
        if (start == Start::Fork) ALOGW("%s=1: Nano forks each game itself (the test switch)", kForkSwitchEnv);
    }
    return std::unique_ptr<LinuxLauncher>(new LinuxLauncherImpl(display, options, start));
}

void setParkedProvision(std::function<void(const std::string& package)> provision) {
    gParkedProvision = std::move(provision);
}

LinuxLauncher* linuxLauncher() {
    return dynamic_cast<LinuxLauncher*>(nanoplat::get().launcher.get());
}

void launchFromHandshake(const controlkeys::LaunchRequest& handshake) {
    LinuxLauncher* launcher = linuxLauncher();
    if (!launcher) {
        ALOGW("launch by %s not started: the platform's launcher is not Linux's", handshake.trigger.c_str());
        return;
    }
    if (!launcher->inCommit()) {
        // Another process wrote the trigger: no Nano launch site is about to exit, so there is no
        // menu end to start it at, and the panel is Nano's.
        ALOGW("launch by %s refused: the trigger was not written by Nano's commitLaunch()",
              handshake.trigger.c_str());
        return;
    }
    const nanoplat::LaunchRequest request = launcher->requestFor(handshake);
    std::string error;
    if (!launcher->launch(request, &error))
        ALOGW("launch by %s not started: %s", handshake.trigger.c_str(), error.c_str());
    // Android's framework sets app_launched when it starts the app, while the home still runs its
    // launch site; threadLoop's exit path waits up to ~10 s for it. On Linux the game starts only
    // once the menu has ended (leaveQueued), and Nano exits after a refused launch too, so the
    // launch is as far as it gets while the menu runs: say so now, and the exit path ends at once.
    // thimsy-session clears the key when the game ends and before it starts Nano again.
    if (getProp(kAppLaunchedKey) != "1") property_set(kAppLaunchedKey, "1");
}

bool switchFromHandshake(std::string* error, bool parkOld) {
    LinuxLauncher* launcher = linuxLauncher();
    if (!launcher) return fail(error, "the platform's launcher is not Linux's");
    return launcher->switchFromHandshake(error, parkOld);
}

std::optional<nanoplat::ChildExit> waitForChild(nanoplat::Launcher& launcher, int pollMs) {
    while (launcher.childRunning()) {
        if (std::optional<nanoplat::ChildExit> e = launcher.pollChild()) return e;
        usleep((useconds_t)(pollMs > 0 ? pollMs : 1) * 1000);
    }
    return std::nullopt;
}

void settleParked() {
    if (LinuxLauncher* launcher = linuxLauncher()) launcher->settleParked();
}

LinuxLauncher::Leave leaveQueued(int* pid) {
    if (pid) *pid = -1;
    LinuxLauncher* launcher = linuxLauncher();
    if (!launcher) return LinuxLauncher::Leave::NoLaunch;
    std::string error;
    const LinuxLauncher::Leave end = launcher->startAndLeave(pid, &error);
    if (end == LinuxLauncher::Leave::NotStarted && !error.empty())
        ALOGW("the queued launch did not start: %s", error.c_str());
    return end;
}

LinuxLauncher::Leave launchAgain(const std::string& fromPid) {
    LinuxLauncher* launcher = linuxLauncher();
    if (!launcher) return LinuxLauncher::Leave::NoLaunch;
    std::string error;
    if (launcher->queueAgain(fromPid, &error)) {
        ALOGI("Nano %s crashed with this launch queued: handed over now", fromPid.c_str());
    } else {
        ALOGW("the launch of Nano %s, which crashed, is not started: %s", fromPid.c_str(), error.c_str());
    }
    int pid = -1;
    return leaveQueued(&pid);
}

std::optional<nanoplat::ChildExit> runQueued(int pollMs) {
    LinuxLauncher* launcher = linuxLauncher();
    if (!launcher) return std::nullopt;
    std::string error;
    if (!launcher->startQueued(&error)) {
        if (!error.empty()) ALOGW("the queued launch did not start: %s", error.c_str());
        return std::nullopt;
    }
    return waitForChild(*launcher, pollMs);
}

}  // namespace launcher
}  // namespace nanolinux
