// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Launch.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <sstream>

#include "NanoAutoState.h"
#include "NanoBrowserPad.h"
#include "NanoDpadAxis.h"
#include "NanoKeepRule.h"
#include "NanoLowMem.h"
#include "core/GpuEnv.h"
#include "core/LaunchEnd.h"
#include "core/LaunchViews.h"
#include "core/NanoJail.h"
#include "core/Programs.h"
#include "core/Requests.h"
#include "core/SleepPlan.h"
#include "modules/Battery.h"
#include "io/Cgroup.h"
#include "io/DriveCovers.h"
#include "io/LaunchViews.h"
#include "io/Privileges.h"
#include "io/Proc.h"
#include "io/ProgramMounts.h"
#include "thimsy/atomic_file.h"
#include "thimsy/padd_protocol.h"

namespace thimsy {
namespace session {
namespace launch {
namespace {

bool fail(std::string* err, const std::string& why) {
    if (err) *err = why;
    return false;
}

bool oneOf(const std::string& v, std::initializer_list<const char*> set) {
    for (const char* s : set) {
        if (v == s) return true;
    }
    return false;
}

// launch.json's strings are file names as the drive has them, not always UTF-8.
constexpr json::ParseOptions kFileNames{true};

bool goodText(const std::string& s) {
    return s.find('\0') == std::string::npos && s.find('\n') == std::string::npos;
}

bool socketPair(int fds[2]) { return socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, fds) == 0; }

ChannelPairFn gChannelPair = nullptr;

std::vector<std::string> words(std::string_view text) {
    std::vector<std::string> out;
    std::istringstream in{std::string(text)};
    std::string w;
    while (in >> w) out.push_back(w);
    return out;
}

// The text after the first `n` words (for a <why> that has spaces).
std::string restAfter(std::string_view text, size_t n) {
    size_t i = 0;
    for (size_t k = 0; k < n; ++k) {
        while (i < text.size() && text[i] == ' ') ++i;
        while (i < text.size() && text[i] != ' ') ++i;
    }
    while (i < text.size() && text[i] == ' ') ++i;
    return std::string(text.substr(i));
}

}  // namespace

bool validDefinitionId(std::string_view id) {
    if (id.empty() || id.size() > 64) return false;
    for (size_t i = 0; i < id.size(); ++i) {
        const char c = id[i];
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!alnum && (i == 0 || (c != '.' && c != '_' && c != '-'))) return false;
    }
    return true;
}

bool parseSpec(std::string_view text, Spec* out, std::string* err) {
    json::Value v;
    std::string perr;
    if (!json::parse(text, &v, &perr, kFileNames)) return fail(err, "not JSON: " + perr);
    if (!v.isObject()) return fail(err, "not a JSON object");
    Spec s;
    s.text = std::string(text);
    if (const json::Value* ver = v.find("version")) {
        if (!ver->isInt() || ver->asInt() != 1) return fail(err, "version must be 1");
    }
    for (const json::Member& m : v.members()) {
        if (m.value.isString()) s.extra[m.key] = m.value.asString();
    }
    s.definition = v["definition"].asString("");
    if (!validDefinitionId(s.definition)) return fail(err, "no valid \"definition\"");
    s.definitionFrom = v["definition_from"].asString("");
    if (!s.definitionFrom.empty() && !oneOf(s.definitionFrom, {"user", "image"})) {
        return fail(err, "\"definition_from\" must be user or image");
    }
    s.kind = v["kind"].asString("");
    const json::Value& argv = v["argv"];
    if (!argv.isArray() || argv.size() == 0) return fail(err, "\"argv\" must be a list of strings");
    for (const json::Value& a : argv.elements()) {
        if (!a.isString() || a.asString().empty() || a.asString().find('\0') != std::string::npos) {
            return fail(err, "\"argv\" must be a list of non-empty strings");
        }
        s.argv.push_back(a.asString());
    }
    const json::Value& env = v["env"];
    if (!env.isNull()) {
        if (!env.isObject()) return fail(err, "\"env\" must be an object of strings");
        for (const json::Member& m : env.members()) {
            if (!isEnvName(m.key) || !m.value.isString() || !goodText(m.value.asString())) {
                return fail(err, "bad \"env\" entry \"" + m.key + "\"");
            }
            s.env.emplace_back(m.key, m.value.asString());
        }
    }
    if (const json::Value* rot = v.find("rotation")) {
        if (!rot->isInt() || !oneOf(std::to_string(rot->asInt()), {"0", "90", "180", "270"})) {
            return fail(err, "\"rotation\" must be 0, 90, 180 or 270");
        }
        s.rotation = static_cast<int>(rot->asInt());
    }
    if (const json::Value* g = v.find("close_grace_ms")) {
        if (!g->isNull()) {
            if (!g->isInt() || g->asInt() < 0 || g->asInt() > 60000) {
                return fail(err, "\"close_grace_ms\" must be 0 to 60000");
            }
            s.closeGraceMs = static_cast<Ms>(g->asInt());
        }
    }
    s.display = v["display"].asString("kms");
    if (!oneOf(s.display, {"kms", "wayland"})) return fail(err, "\"display\" must be kms or wayland");
    s.hook = v["hook"].asString("");
    if (!s.hook.empty() && !oneOf(s.hook, {"linked", "preload", "none"})) {
        return fail(err, "\"hook\" must be linked, preload or none");
    }
    s.sdl = v["sdl"].asString("system");
    if (!oneOf(s.sdl, {"system", "preload"})) return fail(err, "\"sdl\" must be system or preload");
    s.abi = v["abi"].asString("");
    if (!s.abi.empty() && !oneOf(s.abi, {"aarch64", "armhf"})) return fail(err, "\"abi\" must be aarch64 or armhf");
    s.output = v["output"].asString("");
    s.cwd = v["cwd"].asString("");
    if (!s.cwd.empty() && (s.cwd[0] != '/' || !goodText(s.cwd))) return fail(err, "\"cwd\" must be an absolute path");
    s.rom = v["rom"].asString("");
    if (v["browser"].asString("") == "1") s.url = v["url"].asString("");   // a page is a browser's alone
    if (out) *out = std::move(s);
    return true;
}

std::string definitionKind(const json::Value& def) {
    if (def["kind"].isString()) return def["kind"].asString();
    const json::Value& entries = def["launch"]["linux"];
    if (entries.isObject() && entries["kind"].isString()) return entries["kind"].asString();
    if (entries.isArray() && entries.size() > 0 && entries[size_t{0}]["kind"].isString()) return entries[size_t{0}]["kind"].asString();
    return "";
}

bool definitionBrowser(const json::Value& def) {
    const json::Value* b = def.find("browser");
    return b && b->isBool() && b->asBool();
}

std::vector<std::string> definitionDirs(bool safeMode, const std::string& from) {
    if (safeMode || from == "image") return {kShippedDefinitions};
    return {kUserDefinitions, kShippedDefinitions};
}

bool checkAgainstDefinition(Spec* spec, const std::string& defKind, bool defBrowser, bool safeMode, std::string* err) {
    if (!defKind.empty()) {
        if (!spec->kind.empty() && spec->kind != defKind) {
            return fail(err, "launch.json says kind " + spec->kind + ", the definition says " + defKind);
        }
        spec->kind = defKind;
    }
    if (spec->kind.empty()) return fail(err, "no kind for " + spec->definition);
    if (!oneOf(spec->kind, {"retroarch", "standalone", "port", "app"})) return fail(err, "unknown kind " + spec->kind);
    // OA-45: uinput goes only to a port, and only the definition can say it is one.
    if (spec->kind == "port" && defKind != "port") return fail(err, "only a port definition may launch a port");
    if (spec->kind == "port" && safeMode) return fail(err, "safe mode starts no ports");
    if (spec->hook.empty()) spec->hook = spec->kind == "retroarch" ? "linked" : "preload";
    // CU-BROWSER: only the definition makes a launch a browser (padd drives it as one), and only
    // an app is one (NanoEmuDefs refuses the rest; a definition read here is held to the same).
    spec->browser = defBrowser && spec->kind == "app";
    if (!spec->browser) spec->url.clear();
    return true;
}

bool builtInConnector(std::string_view name) {
    for (std::string_view type : {"DSI-", "eDP-", "LVDS-", "DPI-"}) {
        if (name.compare(0, type.size(), type) == 0) return true;
    }
    return false;
}

void moveSpec(Spec* spec, const std::string& output) {
    json::Value v;
    std::string err;
    if (json::parse(spec->text, &v, &err, kFileNames) && v.isObject()) {
        v.set("output", output);
        // Thimsy's SDL turns a program only on the screen it was started on: a live turn is the hook's now.
        if (v.find("sdl_program") != nullptr) v.set("sdl_program", "0");
        spec->text = json::write(v);
    }
    spec->output = output;
}

// The launch's package, as the parked list names it: launch.json's, else the definition's id.
std::string packageOf(const Spec& spec) {
    const auto pkg = spec.extra.find("package");
    return pkg == spec.extra.end() || pkg->second.empty() ? spec.definition : pkg->second;
}

GameInfo gameInfoOf(const Spec& spec) {
    GameInfo g;
    g.definition = spec.definition;
    g.kind = spec.kind;
    g.abi = spec.abi;
    g.hook = spec.hook == "none" ? "off" : "on";
    g.display = spec.display;
    for (const auto& kv : spec.extra) {
        // Not the page either: only this module needs it (parkedChoice), and it may be private.
        if (!oneOf(kv.first, {"definition", "kind", "abi", "display", "browser", "url"})) g.extra[kv.first] = kv.second;
    }
    // The defaults the spec filled in, as fields (the raw hook mode and sdl choice).
    g.extra["hook"] = spec.hook;
    g.extra["sdl"] = spec.sdl;
    // The launch's rotation, for ShaderPreload's THIMSY_PANEL_ROTATION (CU-SHADER-PKG-4).
    g.extra["rotation"] = std::to_string(spec.rotation);
    if (spec.browser) g.extra["browser"] = "1";
    return g;
}

void overlayEnvironment(const GameInfo& game, bool withStage, const std::function<bool(const std::string&)>& exists,
                        Env* env) {
    if (game.display == "wayland") return;   // O7's Stage sets its own
    env->set("SDL_VIDEODRIVER", "kmsdrm");
    env->set("SDL_JOYSTICK_HIDAPI", "0");
    // SDL's udev monitor hears nothing from libudev-zero: with this it watches /dev/input itself, so
    // a pad that joins or leaves during a game is noticed (CU-SEEDLESS-PIN-5).
    env->set("SDL_JOYSTICK_DISABLE_UDEV", "1");
    if (withStage) {
        env->set("THIMSY_OVERLAY_SOCK", kOverlaySock);
        env->set("THIMSY_RESCUE_SOCK", kRescueSock);   // the stage runs thimsy-rescue beside the overlay
    }
    const bool armhf = game.abi == "armhf";
    auto field = [&](const char* name) {
        auto it = game.extra.find(name);
        return it == game.extra.end() ? std::string() : it->second;
    };
    if (field("hook") == "preload") {
        const std::string lib = armhf ? kHookLib32 : kHookLib;
        if (exists(lib)) env->prepend("LD_PRELOAD", lib);
    }
    if (field("sdl") == "preload") {
        const std::string lib = armhf ? kSdlLib32 : kSdlLib;
        if (exists(lib)) env->prepend("LD_PRELOAD", lib);   // ahead of the hook and of a bundled SDL2
    }
    // CU-W40-D4-4, CU-TURN-6: on a turned output the plane hook turns a game whose definition says so
    // (rotation mode "hook"), and a port: its script may start a program with an SDL of its own, which
    // turns nothing. "auto" leaves out a program that turns itself, as one on Thimsy's SDL does.
    const std::string rotation = field("rotation");
    if (field("hook") == "none" || rotation.empty() || rotation == "0") return;
    if (field("rotation_mode") == kRotationModeHook)
        env->set(kTurnCopyVar, "1");
    else if (game.kind == "port" && field("rotation_mode") == kRotationModeSdl)
        env->set(kTurnCopyVar, "auto");
}

void setEntry(std::vector<std::string>* entries, const std::string& name, const std::string& value) {
    const std::string prefix = name + "=";
    for (std::string& e : *entries) {
        if (e.compare(0, prefix.size(), prefix) == 0) {
            e = prefix + value;
            return;
        }
    }
    entries->push_back(prefix + value);
}

std::vector<std::string> mergeGameEnvironment(const Spec& spec, const Env& session) {
    Env e;
    // Init's HOME is "/", which is read-only: the game's caches and its "~" are under /storage, in the
    // folders its view opens to it (core/LaunchViews.h). A definition's own HOME wins.
    e.set("HOME", kStorageDir);
    for (const auto& kv : spec.env) e.set(kv.first, kv.second);
    for (const std::string& entry : session.entries()) {
        const size_t eq = entry.find('=');
        if (eq == std::string::npos) continue;
        const std::string name = entry.substr(0, eq);
        const std::string value = entry.substr(eq + 1);
        if (name == "LD_PRELOAD") {
            e.prepend(name, value);
        } else if (name == kMesaCacheLimitKey && e.has(name)) {
            continue;   // a default (core/GpuEnv.h): the definition's own wins
        } else {
            e.set(name, value);
        }
    }
    return e.entries();
}

std::vector<std::string> stageArgv(const std::string& program, const Spec& spec, const std::string& gameCgroup,
                                   const std::string& launchFile, const std::string& sysfsRoot) {
    std::vector<std::string> a = {program, "--display", spec.display, "--def", spec.definition};
    auto add = [&a](const char* flag, const std::string& value) {
        if (value.empty()) return;
        a.push_back(flag);
        a.push_back(value);
    };
    add("--output", spec.output);
    add("--rotation", std::to_string(spec.rotation));
    add("--cgroup", gameCgroup);
    add("--launch", launchFile);
    add("--sysfs", sysfsRoot);
    return a;
}

ChanIn parseChannel(std::string_view packet) {
    while (!packet.empty() && (packet.back() == '\n' || packet.back() == '\r')) packet.remove_suffix(1);
    ChanIn m;
    const std::vector<std::string> w = words(packet);
    if (w.empty()) {
        m.why = "empty message";
        return m;
    }
    if (w[0] == "hello" && w.size() == 2 && w[1].find_first_not_of("0123456789") == std::string::npos &&
        w[1].size() < 6) {
        m.kind = ChanKind::Hello;
        m.version = std::stoi(w[1]);
        return m;
    }
    if (w[0] == "between" && w.size() == 1) {
        m.kind = ChanKind::Between;
        return m;
    }
    if (w[0] == "next-failed") {
        m.kind = ChanKind::NextFailed;
        m.why = restAfter(packet, 1);
        return m;
    }
    if (w[0] == "spawn") {
        // stdin, stdout, stderr: each at most once, in that order.
        static const char* const kOrder[] = {"stdin", "stdout", "stderr"};
        size_t next = 0;
        for (size_t i = 1; i < w.size(); ++i) {
            size_t k = next;
            while (k < 3 && w[i] != kOrder[k]) ++k;
            if (k == 3) {
                m.why = "spawn: bad name \"" + w[i] + "\"";
                return m;
            }
            m.names.push_back(w[i]);
            next = k + 1;
        }
        m.kind = ChanKind::Spawn;
        return m;
    }
    // Exactly the three signals the stage's ladder and thaw send, by name.
    if (w.size() == 2 && w[0] == "signal") {
        if (w[1] == "term") m.signal = SIGTERM;
        if (w[1] == "cont") m.signal = SIGCONT;
        if (w[1] == "kill") m.signal = SIGKILL;
        if (m.signal != 0) {
            m.kind = ChanKind::Signal;
            return m;
        }
    }
    if ((w.size() == 2 || (w.size() == 3 && w[2] == "saved")) && w[0] == "closed" &&
        (w[1] == "graceful" || w[1] == "term" || w[1] == "killed")) {
        m.kind = ChanKind::Closed;
        m.why = w[1];
        m.saved = w.size() == 3;
        return m;
    }
    // Keep Running (parity item 19): the stage froze the game for the home, or thawed it again.
    if (w[0] == "parked" && w.size() == 1) {
        m.kind = ChanKind::Parked;
        return m;
    }
    if (w[0] == "unparked" && w.size() == 1) {
        m.kind = ChanKind::Unparked;
        return m;
    }
    if (w[0] == "unpark-failed") {
        m.kind = ChanKind::UnparkFailed;
        m.why = restAfter(packet, 1);
        return m;
    }
    if (w.size() >= 2 && w[1] == "sleep") {
        if (w[0] == "frozen" && w.size() == 2) m.kind = ChanKind::Frozen;
        if (w[0] == "thawed" && w.size() == 2) m.kind = ChanKind::Thawed;
        if (w[0] == "freeze-failed") m.kind = ChanKind::FreezeFailed;
        if (w[0] == "thaw-failed") m.kind = ChanKind::ThawFailed;
        if (m.kind == ChanKind::FreezeFailed || m.kind == ChanKind::ThawFailed) m.why = restAfter(packet, 2);
        if (m.kind != ChanKind::Invalid) return m;
    }
    m.why = "unknown message \"" + std::string(packet.substr(0, 40)) + "\"";
    return m;
}

std::string exitedMessage(pid_t pid, int st) {
    if (WIFSIGNALED(st)) return "exited " + std::to_string(pid) + " signal " + std::to_string(WTERMSIG(st));
    return "exited " + std::to_string(pid) + " code " + std::to_string(WIFEXITED(st) ? WEXITSTATUS(st) : 0);
}

void setChannelPairForTest(ChannelPairFn fn) { gChannelPair = fn; }

bool keepRunningHere(bool marker, const std::string& meminfo) {
    return marker && !android::lowmem::lowMemory(android::lowmem::memTotalKb(meminfo));
}

std::string parkedKey(const std::vector<ParkedEntry>& entries) {
    std::string out;
    // From the newest back: a value over the store's limit would be refused and the key keep its old one.
    for (auto e = entries.rbegin(); e != entries.rend(); ++e) {
        if (e->closing) continue;
        const std::string one = std::to_string(e->n) + ":" + e->package;
        if (one.size() + (out.empty() ? 0 : 1 + out.size()) > kMaxValueLength) break;
        out = out.empty() ? one : one + "," + out;
    }
    return out;
}

std::string parkedJson(const std::vector<ParkedEntry>& entries) {
    json::Value list = json::Value::array();
    for (const ParkedEntry& e : entries) {
        json::Value o = json::Value::object();
        o.set("n", e.n);
        o.set("definition", e.definition);
        o.set("package", e.package);
        o.set("rom", e.rom);
        o.set("parked_at", e.parkedAt);
        if (e.closing) o.set("closing", true);
        list.push(std::move(o));
    }
    json::WriteOptions opts;
    opts.indent = 2;
    return json::write(list, opts) + "\n";
}

bool guardsPortDevices(bool guarded, bool portLives, bool anyLives) { return portLives || (guarded && anyLives); }

int parkedCloseArg(const std::string& arg) {
    const std::string prefix = "close:";
    if (arg.compare(0, prefix.size(), prefix) != 0) return 0;
    const std::string num = arg.substr(prefix.size());
    if (num.empty() || num.size() > 9 || num.find_first_not_of("0123456789") != std::string::npos) return 0;
    return std::stoi(num);
}

}  // namespace launch

namespace {

using namespace launch;
namespace keeprule = android::keeprule;

// The GPU pack draws in software (gpu.json's env, tools/gpu_pack.py): every wait on a frame is longer.
bool softwareGpu(const Context& ctx) {
    const std::vector<std::string> gpu = ctx.gpuEnvironment();
    return std::find(gpu.begin(), gpu.end(), "LIBGL_ALWAYS_SOFTWARE=1") != gpu.end();
}

enum TimerId { kTimerNanoExit = 1, kTimerSpawnWait, kTimerReap, kTimerReplace, kTimerParkedReap, kTimerMemPoll, kTimerThen, kTimerStage, kTimerPicture };
enum FdId { kFdChannel = 1, kFdParkedChannel, kFdPressure };

// What a launched child does between fork and exec, as root (io/Proc.h's preExec). Everything is
// made before fork; the child only makes system calls.
struct ChildSetup {
    std::string procsPath;       // the cgroup's cgroup.procs to join; "" for none
    int rtprio = 0;
    bool rtprioRequired = false; // the game's limit is lowered (always allowed); the stage's raised
    int inFd = -1;               // dup'ed to 0, 1, 2 when >= 0 (stdout falls back to errFd)
    int outFd = -1;
    int errFd = -1;
    int channelFd = -1;          // dup'ed to 3 (the stage's launch channel)
    // A module's descriptor for this child (Module::launchFds: DUAL-1's display lease) and the
    // number it gets: kLaunchFdNumber for the game, kStageLeaseFd for the stage. -1 for none.
    int keepFd = -1;
    int keepAs = -1;
    std::string cwd;
    std::vector<std::string> jailMask;   // core/NanoJail.h: applied first, as root; both empty for none
    std::vector<std::string> jailDirs;
    std::shared_ptr<PreparedViews> views;   // the game's files (io/LaunchViews.h); null for the stage
    std::shared_ptr<ProgramMounts> programs;   // its programs from the games drive; null without any
    // The user it becomes: nano for the stage, game or app for what it runs (core/Accounts.h).
    bool dropUser = false;
    const char* userName = "nano";
    // creds.limits: RLIMIT_NICE and RLIMIT_MEMLOCK, set while still root (rtprio above is the
    // launch's own): the stage's, whose overlay and rescue screen lock their memory and raise
    // their priority as they did as root. Left as inherited (negative) for the game.
    UserCreds creds;
};

std::function<bool(std::string*)> childSetup(ChildSetup cs) {
    return [cs](std::string* err) -> bool {
        // Nano's eMMC jail (decision I40), as when Nano forked the game: fail closed, as for Nano.
        if ((!cs.jailMask.empty() || !cs.jailDirs.empty()) && !applyJail(cs.jailMask, cs.jailDirs, err)) {
            return false;
        }
        // Before any descriptor below is given its number: the views are descriptors too.
        if (cs.views && !applyLaunchViews(*cs.views, !cs.jailMask.empty() || !cs.jailDirs.empty(), err)) {
            *err = "the game's folders could not be prepared: " + *err;
            return false;
        }
        if (cs.programs && !applyPrograms(*cs.programs, err)) {
            *err = "the program could not be mounted: " + *err;
            return false;
        }
        if (!cs.procsPath.empty() && !CgroupTree::joinSelf(cs.procsPath.c_str())) {
            *err = "cannot join the cgroup " + cs.procsPath + ": " + strerror(errno);
            return false;
        }
        struct rlimit rl;
        rl.rlim_cur = static_cast<rlim_t>(cs.rtprio);
        rl.rlim_max = static_cast<rlim_t>(cs.rtprio);
        if (setrlimit(RLIMIT_RTPRIO, &rl) != 0) {
            if (cs.rtprioRequired) {
                *err = std::string("RLIMIT_RTPRIO: ") + strerror(errno);
                return false;
            }
            const char msg[] = "thimsy-session: RLIMIT_RTPRIO not set\n";
            ssize_t n = write(2, msg, sizeof msg - 1);
            (void)n;
        }
        // The kept descriptor first moves above every number given out below, so no dup2 there
        // closes it (it is close-on-exec there; the dup2 to keepAs clears that).
        int keep = -1;
        if (cs.keepFd >= 0 && cs.keepAs >= 0) {
            keep = fcntl(cs.keepFd, F_DUPFD_CLOEXEC, 64);
            if (keep < 0) {
                *err = std::string("launch descriptor: ") + strerror(errno);
                return false;
            }
        }
        const int out = cs.outFd >= 0 ? cs.outFd : cs.errFd;
        if ((cs.inFd >= 0 && dup2(cs.inFd, 0) < 0) || (out >= 0 && dup2(out, 1) < 0) ||
            (cs.errFd >= 0 && dup2(cs.errFd, 2) < 0)) {
            *err = std::string("stdio: ") + strerror(errno);
            return false;
        }
        if (cs.channelFd >= 0) {
            if (cs.channelFd == 3) {
                if (fcntl(3, F_SETFD, 0) != 0) {   // dup2(3, 3) would keep close-on-exec
                    *err = std::string("launch channel: ") + strerror(errno);
                    return false;
                }
            } else if (dup2(cs.channelFd, 3) < 0) {
                *err = std::string("launch channel: ") + strerror(errno);
                return false;
            }
        }
        if (keep >= 0 && dup2(keep, cs.keepAs) < 0) {
            *err = std::string("launch descriptor: ") + strerror(errno);
            return false;
        }
        if (!cs.cwd.empty() && chdir(cs.cwd.c_str()) != 0) {
            *err = "cd " + cs.cwd + ": " + strerror(errno);
            return false;
        }
        // io/Privileges.h: the limits (one that cannot be set is said in the child's log and
        // skipped), the user, then no_new_privs, so no set-uid program in the image gives a
        // game or the stage root back.
        if (cs.dropUser) {
            // The pipes are the stage's (nano's): a game that opens /dev/stdout again needs them its own.
            if (!givePipes(cs.creds.uid, err)) return false;
            if (!dropToUser(cs.creds, err)) {
                *err = std::string("dropping to ") + cs.userName + ": " + *err;
                return false;
            }
        }
        return true;
    };
}

void logMissingGroups(Context& ctx, const std::vector<std::string>& missing) {
    for (const std::string& g : missing) ctx.log("no group " + g + " in /etc/group: the launch runs without it");
}

void closeFd(int* fd) {
    if (*fd >= 0) close(*fd);
    *fd = -1;
}

Ms realNow() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<Ms>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

// One packet from the channel: 1 read (text, fds), 0 the peer closed, -1 nothing to read, -2 error.
int recvPacket(int fd, std::string* text, std::vector<int>* fds) {
    char buf[512];
    alignas(struct cmsghdr) char ctl[CMSG_SPACE(sizeof(int) * 4)];
    struct iovec iov;
    iov.iov_base = buf;
    iov.iov_len = sizeof buf;
    struct msghdr msg;
    memset(&msg, 0, sizeof msg);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = ctl;
    msg.msg_controllen = sizeof ctl;
    ssize_t n;
    do {
        n = recvmsg(fd, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    } while (n < 0 && errno == EINTR);
    if (n < 0) return errno == EAGAIN || errno == EWOULDBLOCK ? -1 : -2;
    fds->clear();
    for (struct cmsghdr* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
        const size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        for (size_t i = 0; i < count; ++i) {
            int f;
            memcpy(&f, CMSG_DATA(c) + i * sizeof(int), sizeof f);
            fds->push_back(f);
        }
    }
    if (n == 0 && fds->empty()) return 0;   // SOCK_SEQPACKET: a zero-length read is the peer's close
    text->assign(buf, static_cast<size_t>(n));
    if (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) text->assign("(truncated)");
    return 1;
}

bool sendPacket(int fd, const std::string& text, int passFd = -1) {
    struct iovec iov;
    iov.iov_base = const_cast<char*>(text.data());
    iov.iov_len = text.size();
    struct msghdr msg;
    memset(&msg, 0, sizeof msg);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    alignas(struct cmsghdr) char ctl[CMSG_SPACE(sizeof(int))];
    if (passFd >= 0) {
        memset(ctl, 0, sizeof ctl);
        msg.msg_control = ctl;
        msg.msg_controllen = sizeof ctl;
        struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &passFd, sizeof(int));
    }
    ssize_t n;
    do {
        n = sendmsg(fd, &msg, MSG_NOSIGNAL | MSG_DONTWAIT);
    } while (n < 0 && errno == EINTR);
    return n == static_cast<ssize_t>(text.size());
}

// A /proc (or sysfs) value: written in place, never through a temporary file.
bool writeProc(const std::string& path, const std::string& value) {
    const int fd = open(path.c_str(), O_WRONLY | O_TRUNC | O_CLOEXEC);
    if (fd < 0) return false;
    const ssize_t n = write(fd, value.data(), value.size());
    close(fd);
    return n == static_cast<ssize_t>(value.size());
}

std::string howEnded(int st) {
    if (WIFSIGNALED(st)) return "signal " + std::to_string(WTERMSIG(st));
    return "exit " + std::to_string(WIFEXITED(st) ? WEXITSTATUS(st) : 0);
}

// Whether this child has ended and only waits to be reaped.
bool hasEnded(pid_t pid) {
    siginfo_t si;
    memset(&si, 0, sizeof si);
    return pid > 0 && waitid(P_PID, static_cast<id_t>(pid), &si, WEXITED | WNOHANG | WNOWAIT) == 0 && si.si_pid == pid;
}

class LaunchModule : public Module {
 public:
    explicit LaunchModule(LaunchIo io) : io_(std::move(io)) {}

    const char* name() const override { return "Launch"; }

    void declare(Declarations& d) override {
        d.verb("launch");
        d.verb("next");
        d.verb(padd::kBrowserCursorVerb);
        d.watch(kKeyNanoOnCard);
        d.watch(padd::kMouseSaidKey);
        d.watch(padd::kDpadAxisSaidKey);
        d.watch(padd::kBrowserHintSaidKey);
        d.sleepStep(SleepPhase::PreSuspend, kFreezeRank, "freeze");
        d.sleepStep(SleepPhase::PostWake, kThawRank, "thaw");
    }

    bool start(Context& ctx) override;
    void stop(Context& ctx) override;
    std::string onRequest(Context& ctx, const Request& r) override;
    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override;
    void onTimer(Context& ctx, int id) override;
    void onFdReady(Context& ctx, int fd, int id) override;
    void onLaunchReady(Context& ctx) override;
    Ms closeGame(Context& ctx, bool now, bool* running) override;
    bool launchOpen(Context&) override { return phase_ != Phase::Idle || !parked_.empty(); }
    void gameEnvironment(Context& ctx, const GameInfo& game, Env& env) override;
    void coverDrive(Context& ctx, const std::string& drive, bool on) override;
    void onLaunchFiles(Context& ctx, const std::string& err) override;
    void onSleepStep(Context& ctx, SleepPhase phase, const std::string& id) override;

 private:
    // WaitingForReplace: Nano has gone for a launch that replaces a parked one, whose ladder runs.
    // WaitingForFiles: Nano has gone, and a module gets the launch's files ready (the ports' image).
    enum class Phase {
        Idle, WaitingForNano, Starting, Running, Between, StartingNext, Ending, WaitingForReplace, WaitingForFiles
    };
    enum class Answer { Ok, Failed, None };

    struct Active {
        int n = 0;
        Spec spec;
        Request request;
        bool answered = false;
        bool withStage = false;
        bool hasCgroup = false;
        pid_t stagePid = 0;   // until reaped
        pid_t gamePid = 0;    // until reaped
        bool gameSpawned = false;
        bool ranPort = false;   // a port has run in it: its processes may live until the cgroup is empty
        int channel = -1;
        Ms endingSince = 0;
        bool warnedSlow = false;
        bool stateSaved = false;   // the stage's `closed <how> saved` for this launch (parity-07)
        bool frozenBySession = false;
        bool stageSilentAtFreeze = false;
        // What the modules gave this launch's children (Module::launchFds); theirs to close.
        int gameFd = -1;
        int overlayFd = -1;
        // A switch (parity item 4): the candidate next game, its request, and whether the stage
        // has said between. The original launch request stays answered as it was.
        Spec nextSpec;
        Request nextRequest;
        bool nextPending = false;
        bool nextAnswered = true;
        bool switchFailed = false;  // stage status 4: home with launch_failed notice
        // How its program ended, and where that one's output begins in game.log (core/LaunchEnd.h).
        ProgramEnd end;
        Ms gameSince = 0;
        off_t gameLogAt = 0;
        bool filesReady = false;    // the modules have been asked for its files
        std::shared_ptr<ProgramMounts> programs;   // its programs' devices (Module::mountPrograms)
        std::string trouble;        // why its program could not be mounted (programs::trouble)
        // Keep Running (parity item 19).
        bool keep = false;        // its own lease of the panel: it may park behind the home
        std::string keepWhy;      // why it is not kept ("" when it was never asked for)
        int leaseFd = -1;         // this module's copy of the game's lease (gameFd while it is out)
        uint32_t lessee = 0;
        bool resume = false;      // a parked launch coming back (onLaunchReady re-leases it)
        // ... on this screen, as the launch.json of that request has them ("": the built-in one).
        std::string toOutput;
        int toRotation = 0;
        int replaceN = 0;         // this launch replaces parked launch replaceN once it has ended
        Ms parkedAt = 0;
        bool closing = false;     // parked: closed by its ladder or killed (replace, power, eviction)
        std::vector<std::pair<pid_t, std::string>> oomSaved;   // each game process's adj before the park
    };

    // The launch that starts as this one ends or parks, Nano staying down (a switch from the Quick Menu
    // over a game, parity item 4, where Keep Running comes in): the running app is parked for it, or
    // it is itself parked and so cannot be the stage's next game.
    struct Then {
        bool on = false;
        Spec spec;
    };

    bool stageInstalled(Context& ctx) const;
    // The spec's definition file: its kind and browser, and spec's userDefinition and userHome; false with *err.
    bool lookUpDefinition(Context& ctx, Spec* spec, bool safeMode, std::string* kind, bool* browser,
                          std::string* err) const;
    void answer(Context& ctx, const std::string& result);
    void answerNext(Context& ctx, const std::string& result);
    std::string onNextRequest(Context& ctx, const Request& r);
    // `next:park`: launch.json starts once the overlay has parked the running launch.
    std::string onNextAfterPark(Context& ctx);
    // launch.json, checked against its definition; false with *err.
    bool readNextSpec(Context& ctx, Spec* spec, std::string* err) const;
    void startThen(Context& ctx, const Then& then);
    // launch.json says how the running app was started (Nano's live turn reads its rotation there):
    // the active launch's own again after a request for another one was written over it.
    void writeSpecBack(Context& ctx);
    // The parked launches, oldest first, those that close included (marked).
    std::vector<ParkedEntry> parkedEntries() const;
    // What launch.json's spec means for them (keeprule::parkedChoice).
    ParkedChoice choiceFor(const Spec& spec) const;
    // The newest parked launch of this package that is closing (its program may still write its files); -1
    // without one.
    int closingOfPackage(const std::string& package) const;
    // The launch in a_ starts once parked_[i], which closes, has ended (kTimerReplace: closeLimitMs at most).
    void waitForClosing(Context& ctx, size_t i);
    void refuseNext(Context& ctx, const std::string& why);
    // The stage is asked to close the active launch, which ends with the stage's exit; a stage that
    // cannot be asked, or has not exited closeLimitMs later, has it ended by the session.
    void closeActive(Context& ctx, const std::string& why);
    // The launch that waits for Nano's exit is dropped; one that was to come back stays parked.
    void dropWaiting(Context& ctx, const std::string& why);
    // A new launch from launch.json into a_ (parsed and checked against its definition); "" when
    // ready, else "error:<why>" with a_ cleared.
    std::string prepareLaunch(Context& ctx, const Request& r);
    // Holds Nano for a_ (prepared): "" when held (deferred), else "error:<why>" with a_ cleared.
    std::string holdNano(Context& ctx);
    // Parked launch i comes back for the request, or makes way for a_ (prepared): parkedChoice's two.
    std::string resumeParked(Context& ctx, const Request& r, size_t i, const Spec& asked);
    std::string replaceParked(Context& ctx, size_t i);
    // A launch taken out of the list for a resume that does not happen, listed again; one that has lost
    // its game or its stage since is ended there.
    void backToParked(Context& ctx, Active p);
    // That copy cannot come back: launch.json starts as a new launch at its end.
    void startInsteadOfResume(Context& ctx);
    // `launch:close:<n>`: Nano has it closed before it writes the next game's settings.
    std::string closeForLaunch(Context& ctx, int n);
    // onLaunchReady's start of a new launch (the cgroups, the stage or the game).
    void startLaunch(Context& ctx);
    void resumeLaunch(Context& ctx);
    // The launch could not start: answered, Nano comes back and says so, unless a module did (say false).
    void failStart(Context& ctx, const std::string& why, bool say = true);
    // The launch is over and Nano comes back (Context::launchEnded). The card stays open: its last close
    // would take the picture off that Nano goes on from.
    void nanoBack(Context& ctx);
    // What a launch that did not start was for: Nano's word, else the launch's own kind.
    std::string failedKind(Context& ctx, const std::string& kind) const;
    void launchFailedNotice(Context& ctx, const std::string& kind);
    std::string refuseLaunch(Context& ctx, const std::string& kind, const std::string& reply);
    // Why a program that ended at once or with an error did, in this log.
    void logEnd(Context& ctx, const Active& a);
    bool startStage(Context& ctx, std::string* err);
    // Forks the game with the stdio given (-1: the default). Returns its pid, or -1 with *err.
    pid_t spawnGame(Context& ctx, int inFd, int outFd, int errFd, std::string* err);
    std::shared_ptr<PreparedViews> prepareViews(Context& ctx, std::string* err);
    // No process of the launch's game is left: its programs go. One that proved damaged, as programs::trouble.
    std::string dropPrograms(Context& ctx, Active* a);
    void dropCgroup(Context& ctx, const Active& a);
    void updatePorts(Context& ctx);
    // The stage's `signal`, to the launch's own game.
    void signalGame(Context& ctx, const Active& a, int sig);
    void handlePacket(Context& ctx, const std::string& text, std::vector<int>& fds);
    void handleSpawn(Context& ctx, const ChanIn& m, std::vector<int>& fds);
    // Reads the channel until the answer to a freeze or thaw comes, or kSleepAnswerMs pass. Other
    // messages are handled as they come.
    Answer waitSleepAnswer(Context& ctx, ChanKind ok, ChanKind failed);
    void closeChannel(Context& ctx);
    // Reads and handles every packet still queued on the channel, without waiting.
    void drainChannel(Context& ctx);
    void stageExited(Context& ctx, pid_t pid, int st);
    void gameExited(Context& ctx, pid_t pid, int st);
    // Kills everything in the launch (cgroup.kill, else the groups by SIGKILL).
    void killLaunch(Context& ctx);
    void killLaunchOf(Context& ctx, const Active& a);
    void endLaunch(Context& ctx, const std::string& why);
    void checkEnded(Context& ctx);
    void finishLaunch(Context& ctx);
    void clearKeys(Context& ctx);
    void recordQuickResume(Context& ctx);
    bool savesAtPowerOff(Context& ctx) const;
    void setGameKeys(Context& ctx);
    void cleanLeftovers(Context& ctx);

    // ---- Keep Running (parity item 19) ----
    // Decides whether the launch starting now is kept, and takes its lease when it is.
    void decideKeep(Context& ctx);
    // output "": the built-in screen. With gone: no lease of a screen that is not connected (*gone true).
    bool takeLease(Context& ctx, Active* a, const std::string& output, std::string* err, bool* gone = nullptr);
    void releaseLease(Context& ctx, Active* a);
    void dropCard(Context& ctx);
    // The planes a program left turned put upright, for whoever draws next (kms.h). With the card this
    // module holds, else one opened for it.
    void uprightPlanes(Context& ctx);
    // The launcher's picture, where another program comes and not Nano.
    void overlayPlanesOff(Context& ctx);
    // Everything off that is on a screen, where no program is left to draw.
    void screensOff(Context& ctx);
    // Runs fn with card_ open and its master. Not while Dual Screen's module holds the card.
    void asMaster(Context& ctx, const std::function<void()>& fn);
    // The active launch's stage froze it for the home.
    void park(Context& ctx);
    void saveOom(Context& ctx, Active* a);
    void restoreOom(Context& ctx, Active* a);
    // Whether a launch that was parked still has its game, its stage and their channel.
    static bool canComeBack(const Active& p) { return p.gamePid > 0 && p.stagePid > 0 && p.channel >= 0; }
    int parkedIndex(int n) const;
    int parkedByChannel(int fd) const;
    void readParkedChannel(Context& ctx, size_t i);
    // Closes a parked launch by its ladder (`close`, or `close now`), or kills it when its stage is gone.
    void closeParked(Context& ctx, size_t i, bool now, const std::string& why);
    void killParked(Context& ctx, size_t i, const std::string& why);
    // Reaps the parked launches that have ended (no stage, no game, an empty cgroup).
    void checkParked(Context& ctx);
    void finishParked(Context& ctx, size_t i);
    void publishParked(Context& ctx);
    void watchPressure(Context& ctx);
    void unwatchPressure(Context& ctx);
    void onPressure(Context& ctx, const std::string& why);

    LaunchIo io_;
    std::unique_ptr<MountSys> mountSys_;       // the views' (prepareViews), made at the first launch
    std::unique_ptr<ViewNamespaces> viewNs_;   // uses mountSys_
    CgroupTree tree_{"", true};
    bool cgroupOk_ = false;
    int nextN_ = 1;
    Phase phase_ = Phase::Idle;
    Active a_;
    Then then_;
    std::vector<Active> parked_;   // oldest first
    bool portRuns_ = false;    // what updatePorts last told the session
    std::vector<int> stuck_;   // launches that ended with a process still in the cgroup
    int card_ = -1;                // the card while this module is its master (a kept launch's lease is out)
    int held_ = -1;                // the card, open but never its master, while Nano's "Starting..." may be on it
    int psiFd_ = -1;               // the PSI trigger on /proc/pressure/memory; -1 without one
    Ms lastEvict_ = -kEvictGapMs;
};

bool LaunchModule::start(Context& ctx) {
    tree_ = CgroupTree(ctx.path(kCgroupMount), ctx.fakeHw());
    std::string err;
    cgroupOk_ = tree_.ensureMounted(ctx.path("/proc/self/mounts"), &err) && tree_.makeBase(&err);
    if (!cgroupOk_) {
        // CONFIG_CGROUPS is a critical option (kernel-critical.d/cgroup.conf), so this is a kernel
        // or init that does not match the image: launches still run, ended through their groups.
        ctx.kmsg("no launch cgroups (" + err + "): games run without one; helpers that leave the game's group "
                 "survive it");
    }
    cleanLeftovers(ctx);
    // Told even when nothing is left: the session took a launch it found at its start for a port's.
    portRuns_ = !stuck_.empty();
    ctx.portRuns(portRuns_);
    // Keep Running (parity item 19): whether this image keeps apps behind the home, for padd's Back
    // hold, which must agree with the Quick Menu's Cap::KeepRunning (the same marker and cutoff).
    std::string meminfo;
    readFile(ctx.path(kMeminfo), &meminfo);
    const bool keeps = keepRunningHere(ctx.sysfs().exists(kKeepRunningMarker), meminfo);
    ctx.store().set(kKeyKeepRunning, keeps ? "1" : "0");
    onKeyChanged(ctx, kKeyNanoOnCard, ctx.store().get(kKeyNanoOnCard));   // a Nano this session found running
    return true;
}

// Nano has the card. The session opens it too, and keeps it open. Nano leaves its last
// picture ("Starting...") on the screen when it goes for a launch, and the kernel takes that off and
// puts its console there as the card's last file closes (drm_lastclose); Joey64 is then seconds from
// its first frame. This file is not the master and must not become it, or no program could light the
// screen: with Nano there it is not, and it is dropped in case Nano has just gone. It keeps the
// launcher's last picture up on the way home as well (nanoBack).
void LaunchModule::onKeyChanged(Context& ctx, const std::string& key, const std::string& value) {
    if (key == padd::kMouseSaidKey) {
        // padd's Mouse Mode over a game or app; a notice, so it is in Nano's language.
        if (phase_ == Phase::Running && (value == "on" || value == "off"))
            writeNanoNotice(ctx, "mouse_mode", value, kToastMs);
        return;
    }
    if (key == padd::kDpadAxisSaidKey) {
        // The player changed what the built-in D-pad is (CU-DPAD-AXIS): "<n>;<mode>".
        android::dpadaxis::Mode mode;
        if (phase_ == Phase::Running && android::dpadaxis::parseSaid(value, &mode))
            writeNanoNotice(ctx, android::dpadaxis::kNotice, android::dpadaxis::name(mode), kToastMs);
        return;
    }
    if (key == padd::kBrowserHintSaidKey) {
        // The first use of the browser controls on a device that lacks a stick (CU-BROWSER-PADS): which layout.
        android::browserpad::Layout layout;
        if (phase_ == Phase::Running && a_.spec.browser && android::browserpad::parseHint(value, &layout)) {
            writeNanoNotice(ctx, android::browserpad::kHintNotice, value, android::browserpad::kHintMs);
            ctx.store().set(padd::kBrowserHintShownKey, "1");   // never again on this device
        }
        return;
    }
    if (key != kKeyNanoOnCard || value != "1" || held_ >= 0 || !io_.open || !io_.ioctl) return;
    held_ = io_.open(ctx.path(kms::kLeaseCardPath));
    if (held_ < 0) return;   // no card here
    std::string notMaster;
    kms::dropMaster(held_, io_.ioctl, &notMaster);
}

void LaunchModule::nanoBack(Context& ctx) {
    if (held_ >= 0) {   // without it the kernel's console is on the screen by now
        ctx.store().set(kKeyLeftPicture, "1");
        ctx.setTimerIn(kTimerPicture, kLeftPictureMs);
    }
    ctx.launchEnded();
}

// A launch an earlier session of this boot left (it died, or was stopped while a game ran): its
// processes are killed and its cgroups removed, so Nano can take the card. Bounded: start stays
// under a second.
void LaunchModule::cleanLeftovers(Context& ctx) {
    if (cgroupOk_) {
        const std::vector<int> left = tree_.launches();
        for (int n : left) {
            std::string err;
            if (!tree_.kill(tree_.launchDir(n), &err)) {
                for (const std::string& d : {tree_.gameDir(n), tree_.stageDir(n), tree_.launchDir(n)}) {
                    for (pid_t p : tree_.procs(d)) ::kill(p, SIGKILL);
                }
            }
        }
        const Ms until = realNow() + kLeftoverWaitMs;
        for (int n : left) {
            CgroupEvents ev;
            while (tree_.events(tree_.launchDir(n), &ev) && ev.populated && realNow() < until) usleep(20000);
            std::string err;
            if (tree_.removeLaunch(n, &err)) {
                ctx.log("launch-" + std::to_string(n) + " left by an earlier session: killed and removed");
            } else {
                ctx.kmsg("launch-" + std::to_string(n) + " left by an earlier session could not be removed: " + err);
                nextN_ = std::max(nextN_, n + 1);
                stuck_.push_back(n);   // what it ran is not known: as if a port did
            }
        }
    }
    // Keys an earlier session left: no stage runs now.
    ConfigStore& s = ctx.store();
    if (!s.get(kKeyStagePid).empty()) s.set(kKeyStagePid, "");
    if (!s.get(kKeyGameDefinition).empty()) s.set(kKeyGameDefinition, "");
    if (!s.get(kKeyGameKind).empty()) s.set(kKeyGameKind, "");
    if (!s.get(kKeyGameBrowser).empty()) s.set(kKeyGameBrowser, "");
    if (!s.get(kKeyGamePackage).empty()) s.set(kKeyGamePackage, "");
    if (!s.get(kKeyLeftPicture).empty()) s.set(kKeyLeftPicture, "");   // its file of the card went with it
    // Parked launches went with the earlier session's (killed above): none is listed.
    publishParked(ctx);
    int64_t pid = 0;
    const std::string game = s.get(kKeyGamePid);
    if (!game.empty() && (!parseInt64(game, &pid) || pid <= 1 || !alive(static_cast<pid_t>(pid)))) {
        s.set(kKeyGamePid, "");
    }
}

void LaunchModule::stop(Context& ctx) {
    then_ = Then();
    ctx.cancelTimer(kTimerPicture);
    if (!ctx.store().get(kKeyLeftPicture).empty()) ctx.store().set(kKeyLeftPicture, "");
    closeFd(&held_);
    // Parked launches end with the session too (a respawned session finds and kills leftovers anyway), one
    // that was about to come back among them.
    if (phase_ == Phase::WaitingForNano && a_.resume) parked_.push_back(a_);
    for (size_t i = 0; i < parked_.size(); ++i) {
        Active& p = parked_[i];
        killLaunchOf(ctx, p);
        if (p.channel >= 0) {
            ctx.unwatchFd(p.channel);
            closeFd(&p.channel);
        }
        if (p.hasCgroup) {
            const Ms until = realNow() + 200;
            CgroupEvents ev;
            while (tree_.events(tree_.launchDir(p.n), &ev) && ev.populated && realNow() < until) usleep(20000);
            dropCgroup(ctx, p);
        }
    }
    if (!parked_.empty()) {
        parked_.clear();
        publishParked(ctx);
    }
    updatePorts(ctx);
    unwatchPressure(ctx);
    switch (phase_) {
        case Phase::Idle: return;
        case Phase::WaitingForNano:
            ctx.cancelLaunch();
            answer(ctx, "error:the session is stopping");
            phase_ = Phase::Idle;
            a_ = Active();
            return;
        case Phase::WaitingForReplace:
        case Phase::WaitingForFiles:
            answer(ctx, "error:the session is stopping");
            phase_ = Phase::Idle;
            a_ = Active();
            return;
        default: break;
    }
    // The session stops (rcK, or a stop before a respawn): the launch ends with it, so a session
    // started later finds the card free. Bounded wait, then the cgroups go if they are empty.
    answerNext(ctx, "error:the session is stopping");
    ctx.log("the session stops: ending launch " + std::to_string(a_.n));
    killLaunch(ctx);
    closeChannel(ctx);
    if (a_.hasCgroup) {
        const Ms until = realNow() + 500;
        CgroupEvents ev;
        while (tree_.events(tree_.launchDir(a_.n), &ev) && ev.populated && realNow() < until) usleep(20000);
        dropCgroup(ctx, a_);
    }
    if (a_.lessee == 0) uprightPlanes(ctx);
    releaseLease(ctx, &a_);
    clearKeys(ctx);
    phase_ = Phase::Idle;
    a_ = Active();
    updatePorts(ctx);
}

// A launch's cgroup, empty now. One that will not go still has a process in it.
void LaunchModule::dropCgroup(Context& ctx, const Active& a) {
    std::string err;
    if (tree_.removeLaunch(a.n, &err)) return;
    ctx.log("launch-" + std::to_string(a.n) + " stays: " + err);
    stuck_.push_back(a.n);
}

// Whether a port's processes may live, or a program it may have handed its /dev/uinput to: the
// session then keeps devices they make from Nano and from itself (core/InputNodes.h). Told before a
// port's first process and after the last program that ran beside it has gone.
void LaunchModule::updatePorts(Context& ctx) {
    stuck_.erase(std::remove_if(stuck_.begin(), stuck_.end(),
                                    [this](int n) {
                                        CgroupEvents ev;
                                        return !tree_.events(tree_.launchDir(n), &ev) || !ev.populated;
                                    }),
                     stuck_.end());
    bool port = a_.ranPort;
    for (const Active& p : parked_) port = port || p.ranPort;
    const bool on = launch::guardsPortDevices(portRuns_, port, a_.n != 0 || !parked_.empty() || !stuck_.empty());
    if (on == portRuns_) return;
    portRuns_ = on;
    ctx.portRuns(on);
}

bool LaunchModule::stageInstalled(Context& ctx) const {
    return ctx.sysfs().exists(kStageMarker) && access(ctx.tool(kStageBin).c_str(), X_OK) == 0;
}

bool LaunchModule::lookUpDefinition(Context& ctx, Spec* spec, bool safeMode, std::string* kind, bool* browser,
                                    std::string* err) const {
    for (const std::string& dir : definitionDirs(safeMode, spec->definitionFrom)) {
        const std::string path = dir + "/" + spec->definition + ".json";
        std::string text;
        if (!readFile(ctx.path(path), &text)) continue;
        json::Value def;
        std::string perr;
        if (!json::parse(text, &def, &perr) || !def.isObject()) return fail(err, path + " is not a JSON object");
        *kind = definitionKind(def);
        *browser = definitionBrowser(def);
        spec->userDefinition = dir == kUserDefinitions;
        spec->userHome = spec->userDefinition ? userEmulatorHome(def["config"]["home"].asString()) : std::string();
        return true;
    }
    return fail(err, "no definition " + spec->definition + (safeMode ? " (safe mode: shipped ones only)" : ""));
}

void LaunchModule::answer(Context& ctx, const std::string& result) {
    if (a_.answered) return;
    a_.answered = true;
    ctx.answer(a_.request, result);
}

void LaunchModule::answerNext(Context& ctx, const std::string& result) {
    if (a_.nextAnswered) return;
    a_.nextAnswered = true;
    ctx.answer(a_.nextRequest, result);
}

void LaunchModule::refuseNext(Context& ctx, const std::string& why) {
    ctx.log("next refused: " + why + "; closing the launch");
    answerNext(ctx, "error:" + why);
    a_.nextPending = false;
    a_.switchFailed = true;   // as the stage's status 4 says, should the session have to end it
    if (programs::isTrouble(why)) a_.trouble = why;
    closeActive(ctx, "next refused: " + why);
}

void LaunchModule::closeActive(Context& ctx, const std::string& why) {
    a_.end.asked = true;
    if (a_.channel >= 0 && sendPacket(a_.channel, kCloseVerb)) {
        ctx.setTimerIn(kTimerStage, closeLimitMs(a_.spec.closeGraceMs));
        return;
    }
    endLaunch(ctx, why);
}

void LaunchModule::dropWaiting(Context& ctx, const std::string& why) {
    ctx.cancelTimer(kTimerNanoExit);
    ctx.cancelTimer(kTimerReplace);
    ctx.cancelLaunch();
    answer(ctx, "error:" + why);
    const Active asked = a_;
    phase_ = Phase::Idle;
    a_ = Active();
    if (asked.resume) backToParked(ctx, asked);
}

bool LaunchModule::readNextSpec(Context& ctx, Spec* spec, std::string* err) const {
    std::string text;
    if (!readFile(ctx.path(kLaunchJson), &text)) return fail(err, std::string("no ") + kLaunchJson);
    std::string why;
    if (!parseSpec(text, spec, &why)) return fail(err, "launch.json: " + why);
    const bool safeMode = ctx.store().get(kKeySafeMode) == "1";
    std::string defKind;
    bool defBrowser = false;
    if (!lookUpDefinition(ctx, spec, safeMode, &defKind, &defBrowser, err) ||
        !checkAgainstDefinition(spec, defKind, defBrowser, safeMode, err)) {
        return false;
    }
    const std::string trouble = ctx.programTrouble(spec->argv);
    return trouble.empty() || fail(err, trouble);
}

std::string LaunchModule::onNextRequest(Context& ctx, const Request& r) {
    if (r.arg == "park") return onNextAfterPark(ctx);
    if (!r.arg.empty()) return "error:next takes no argument";   // but park
    if (phase_ != Phase::Between || a_.nextPending || then_.on) {
        // Not between: refuse, and (design) send close only when a launch is between/running?
        // Before between the old game may still run; a stray next must not kill it. The design's
        // "otherwise ... sends close" is for a next in Between that fails its checks.
        return "error:not between games";
    }
    a_.nextRequest = r;
    a_.nextAnswered = false;
    a_.nextPending = true;
    Spec spec;
    std::string err;
    if (!readNextSpec(ctx, &spec, &err)) {
        refuseNext(ctx, err);
        return "";
    }
    const bool files = ctx.launchFilesReady(gameInfoOf(spec));
    if (!files || choiceFor(spec).use != ParkedUse::Launch || closingOfPackage(packageOf(spec)) >= 0) {
        // Keep Running: the app is parked behind the home. Another copy of it over the same settings
        // would not do, and its own stage has it frozen: this launch ends, then that one comes back.
        // The same way for a launch whose files take time: the stage would not wait for them.
        ctx.log("next game " + spec.definition + (files ? " is parked: this launch ends and it comes back"
                                                        : " needs its files first: this launch ends, then it starts"));
        then_.on = true;
        then_.spec = spec;
        answerNext(ctx, "ok");
        a_.nextPending = false;
        closeActive(ctx, "a parked app comes back");
        return "";
    }
    a_.nextSpec = spec;
    phase_ = Phase::StartingNext;
    ctx.store().set(kKeyGameDefinition, spec.definition);
    if (ctx.store().get(kKeyGameKind) != spec.kind) ctx.store().set(kKeyGameKind, spec.kind);
    if (a_.channel < 0 || !sendPacket(a_.channel, "next")) {
        refuseNext(ctx, "the stage channel is closed");
        return "";
    }
    ctx.setTimerIn(kTimerStage, kSpawnWaitMs);
    ctx.log("next game " + spec.definition + " (" + spec.kind + ") asked of the stage");
    return "";
}

// The overlay sends this, then the stage's `park` (or `close` when the freeze failed): either way the
// running launch leaves the screen, and launch.json's starts instead of Nano (park, finishLaunch).
std::string LaunchModule::onNextAfterPark(Context& ctx) {
    if (phase_ != Phase::Running || a_.channel < 0) return "error:no game runs";
    Spec spec;
    std::string err;
    if (!readNextSpec(ctx, &spec, &err)) {
        ctx.log("next:park refused: " + err);
        writeSpecBack(ctx);   // the kept app goes on: launch.json is its own again
        return "error:" + err;
    }
    then_.on = true;
    then_.spec = spec;
    ctx.setTimerIn(kTimerThen, closeLimitMs(a_.spec.closeGraceMs));
    ctx.log(spec.definition + " starts once launch " + std::to_string(a_.n) + " is parked");
    return "ok";
}

void LaunchModule::writeSpecBack(Context& ctx) {
    if (a_.spec.text.empty()) return;
    std::string err;
    AtomicWriteOptions opts;
    opts.durable = false;   // the run directory is tmpfs
    // Nano's file: /run/thimsy is sticky, so a file root owns there would block the rename of every
    // later launch.json nano writes.
    opts.keepOwner = true;
    if (!writeFileAtomic(ctx.path(kLaunchJson), a_.spec.text, opts, &err)) ctx.log("launch.json not written back: " + err);
}

std::vector<ParkedEntry> LaunchModule::parkedEntries() const {
    std::vector<ParkedEntry> entries;
    for (const Active& p : parked_) {
        ParkedEntry e;
        e.n = p.n;
        e.definition = p.spec.definition;
        e.package = packageOf(p.spec);
        e.rom = p.spec.rom;
        e.parkedAt = p.parkedAt;
        e.closing = p.closing;
        entries.push_back(e);
    }
    return entries;
}

ParkedChoice LaunchModule::choiceFor(const Spec& spec) const {
    return parkedChoice(parkedEntries(), packageOf(spec), spec.rom, spec.url);
}

int LaunchModule::closingOfPackage(const std::string& package) const {
    for (size_t i = parked_.size(); i-- > 0;) {
        if (parked_[i].closing && packageOf(parked_[i].spec) == package) return static_cast<int>(i);
    }
    return -1;
}

void LaunchModule::waitForClosing(Context& ctx, size_t i) {
    a_.replaceN = parked_[i].n;
    ctx.setTimerIn(kTimerReplace, closeLimitMs(parked_[i].spec.closeGraceMs));
    ctx.log("the launch of " + a_.spec.definition + " waits for parked launch " + std::to_string(a_.replaceN) +
            ", which closes");
}

// Nano is held already, and the launch before has let go of the screen. The app may be parked: it comes
// back, or is closed first (parkedChoice, as for a launch from the home), or it closes already.
void LaunchModule::startThen(Context& ctx, const Then& then) {
    ctx.cancelTimer(kTimerThen);
    ctx.launchFollows();
    overlayPlanesOff(ctx);
    // The overlay that switched ended with its stage: its guard is not left up for the next one.
    if (!ctx.store().get(kKeyKilling).empty()) ctx.store().set(kKeyKilling, "0");
    const ParkedChoice choice = choiceFor(then.spec);
    const int i = choice.use == ParkedUse::Launch ? -1 : parkedIndex(choice.n);
    if (i >= 0 && choice.use == ParkedUse::Resume) {
        a_ = parked_[static_cast<size_t>(i)];
        parked_.erase(parked_.begin() + i);
        a_.answered = true;
        a_.toOutput = then.spec.output;
        a_.toRotation = then.spec.rotation;
        publishParked(ctx);
        if (parked_.empty()) unwatchPressure(ctx);
        resumeLaunch(ctx);
        return;
    }
    a_ = Active();
    a_.spec = then.spec;
    a_.answered = true;
    if (i >= 0) {
        a_.replaceN = parked_[static_cast<size_t>(i)].n;
        phase_ = Phase::WaitingForReplace;
        ctx.setTimerIn(kTimerReplace, closeLimitMs(parked_[static_cast<size_t>(i)].spec.closeGraceMs));
        closeParked(ctx, static_cast<size_t>(i), false, "replaced by a launch of " + then.spec.definition);
        return;
    }
    const int closing = closingOfPackage(packageOf(then.spec));
    if (closing >= 0) {
        phase_ = Phase::WaitingForReplace;
        waitForClosing(ctx, static_cast<size_t>(closing));
        return;
    }
    startLaunch(ctx);
}

std::string LaunchModule::onRequest(Context& ctx, const Request& r) {
    if (r.name == "next") return onNextRequest(ctx, r);
    if (r.name == padd::kBrowserCursorVerb) {
        // padd's Browser Mode (Select + A); the words are gammapad's.
        if (r.arg != "on" && r.arg != "off") return "error:browser-cursor takes on or off";
        if (phase_ != Phase::Running || !a_.spec.browser) return "error:no browser runs";
        return writeNanoToast(ctx, r.arg == "on" ? "Cursor mode ON" : "Cursor mode OFF") ? "ok"
                                                                                        : "error:not written";
    }
    if (const int n = parkedCloseArg(r.arg)) return closeForLaunch(ctx, n);
    if (!r.arg.empty() && r.arg != "failed") return "error:launch takes no argument";   // but close:<n> and failed
    if (phase_ != Phase::Idle) return "error:a launch is already starting or running";
    if (r.arg == "failed") return refuseLaunch(ctx, "", "ok");   // Nano could not hand one over
    // Keep Running (parity item 19): the app may be parked behind the home. The choice is made here,
    // on the list as it is now, never by Nano on a copy an eviction may have changed since.
    ParkedChoice choice;
    Spec asked;
    if (!parked_.empty()) {
        std::string text;
        std::string err;
        if (!readFile(ctx.path(kLaunchJson), &text))
            return refuseLaunch(ctx, "", std::string("error:no ") + kLaunchJson);
        if (!parseSpec(text, &asked, &err)) return refuseLaunch(ctx, "", "error:launch.json: " + err);
        choice = choiceFor(asked);
    }
    if (choice.use == ParkedUse::Resume) return resumeParked(ctx, r, static_cast<size_t>(parkedIndex(choice.n)), asked);
    const std::string err = prepareLaunch(ctx, r);
    if (!err.empty()) return err;
    if (choice.use == ParkedUse::Replace) return replaceParked(ctx, static_cast<size_t>(parkedIndex(choice.n)));
    if (const int closing = closingOfPackage(packageOf(a_.spec)); closing >= 0) {
        // Nano had it closed, or memory pressure did, and it has not ended yet: never two copies of one app
        // over the same files.
        waitForClosing(ctx, static_cast<size_t>(closing));
    }
    return holdNano(ctx);
}

std::string LaunchModule::prepareLaunch(Context& ctx, const Request& r) {
    std::string text;
    if (!readFile(ctx.path(kLaunchJson), &text))
        return refuseLaunch(ctx, "", std::string("error:no ") + kLaunchJson);
    Active next;
    std::string err;
    if (!parseSpec(text, &next.spec, &err)) return refuseLaunch(ctx, "", "error:launch.json: " + err);
    next.request = r;
    a_ = next;
    const bool safeMode = ctx.store().get(kKeySafeMode) == "1";
    std::string defKind;
    bool defBrowser = false;
    if (!lookUpDefinition(ctx, &a_.spec, safeMode, &defKind, &defBrowser, &err) ||
        !checkAgainstDefinition(&a_.spec, defKind, defBrowser, safeMode, &err)) {
        const std::string kind = a_.spec.kind;
        a_ = Active();
        ctx.log("launch refused: " + err);
        return refuseLaunch(ctx, kind, "error:" + err);
    }
    const std::string trouble = ctx.programTrouble(a_.spec.argv);
    if (!trouble.empty()) {
        a_ = Active();
        ctx.log("launch refused: " + trouble);
        return refuseLaunch(ctx, trouble, "error:" + trouble);
    }
    return "";
}

std::string LaunchModule::holdNano(Context& ctx) {
    ctx.log("launch of " + a_.spec.definition + " (" + a_.spec.kind + ") asked for; waiting for Nano to exit");
    phase_ = Phase::WaitingForNano;
    const std::string why = ctx.holdNanoForLaunch();   // onLaunchReady may run inside it
    if (!why.empty()) {
        phase_ = Phase::Idle;
        a_ = Active();
        ctx.log("launch refused: " + why);
        return "error:" + why;
    }
    if (phase_ == Phase::WaitingForNano) ctx.setTimerIn(kTimerNanoExit, kNanoExitWaitMs);
    return "";
}

// The parked launch comes back once Nano has gone (resumeLaunch).
std::string LaunchModule::resumeParked(Context& ctx, const Request& r, size_t i, const Spec& asked) {
    a_ = parked_[i];
    const int n = a_.n;
    parked_.erase(parked_.begin() + static_cast<std::ptrdiff_t>(i));
    a_.resume = true;
    a_.request = r;
    a_.answered = false;
    a_.toOutput = asked.output;
    a_.toRotation = asked.rotation;
    publishParked(ctx);
    if (parked_.empty()) unwatchPressure(ctx);
    ctx.log("resume of parked launch " + std::to_string(n) + " (" + a_.spec.definition + ") asked for; waiting for Nano to exit");
    phase_ = Phase::WaitingForNano;
    const std::string why = ctx.holdNanoForLaunch();   // onLaunchReady may run inside it
    if (!why.empty()) {
        a_.resume = false;   // back where it was, still parked
        parked_.insert(parked_.begin() + static_cast<std::ptrdiff_t>(std::min(static_cast<size_t>(i), parked_.size())),
                       a_);
        a_ = Active();
        phase_ = Phase::Idle;
        publishParked(ctx);
        watchPressure(ctx);
        ctx.log("resume refused: " + why);
        return "error:" + why;
    }
    if (phase_ == Phase::WaitingForNano) ctx.setTimerIn(kTimerNanoExit, kNanoExitWaitMs);
    return "";
}

void LaunchModule::backToParked(Context& ctx, Active p) {
    p.resume = false;
    p.answered = true;
    const bool whole = canComeBack(p);
    parked_.push_back(p);
    if (whole) {
        publishParked(ctx);
        watchPressure(ctx);
        return;
    }
    killParked(ctx, parked_.size() - 1, p.gamePid > 0 ? "its stage ended" : "its game ended");
    checkParked(ctx);
}

// The game or the stage of the copy that was to come back died while Nano was going (the kernel's OOM
// killer takes a parked app first). The user asked for the app, so it starts anew from launch.json, which
// Nano wrote for this request, once nothing of the old copy is left: as after an eviction a moment earlier.
void LaunchModule::startInsteadOfResume(Context& ctx) {
    const Active gone = a_;
    ctx.log("parked launch " + std::to_string(gone.n) + " ended before it could come back: " +
            gone.spec.definition + " starts anew");
    a_ = Active();
    const std::string err = prepareLaunch(ctx, gone.request);
    if (!err.empty()) {
        a_.request = gone.request;
        a_.spec = gone.spec;   // what the notice names
        backToParked(ctx, gone);
        failStart(ctx, err.compare(0, 6, "error:") == 0 ? err.substr(6) : err);
        return;
    }
    a_.replaceN = gone.n;
    phase_ = Phase::WaitingForReplace;
    ctx.setTimerIn(kTimerReplace, closeLimitMs(gone.spec.closeGraceMs));
    backToParked(ctx, gone);   // finishParked starts a_, at once when nothing is left
}

// The same package with another game (Q4), or a browser asked for a page: a_ is the new launch, checked
// already, so a bad launch.json leaves the parked launch alone. The parked one is closed by its ladder
// (it saves as at any quit), and the new launch starts once it has ended, closeLimitMs at most.
std::string LaunchModule::replaceParked(Context& ctx, size_t i) {
    a_.replaceN = parked_[i].n;
    // Nano first: refused, the parked launch stays as it is. onLaunchReady may run inside it, and then
    // waits for the parked one, which is still there.
    const std::string held = holdNano(ctx);
    if (!held.empty()) return held;
    ctx.setTimerIn(kTimerReplace, closeLimitMs(parked_[i].spec.closeGraceMs));
    closeParked(ctx, i, false, "replaced by a launch of " + a_.spec.definition);
    return "";
}

// The same package with another game or a page, asked before Nano writes the new launch's settings, which
// the parked program still has in memory (CU-SEEDLESS-LINUX-9). Its ladder runs now, in any phase; Nano sees
// its end in parked.json, then writes, then asks for the launch, which decides anew on the list as it is
// then. A number that is gone or closing already is no loss: Nano reads the file again.
std::string LaunchModule::closeForLaunch(Context& ctx, int n) {
    const int i = parkedIndex(n);
    if (i < 0 || parked_[static_cast<size_t>(i)].closing) return "error:no parked launch " + std::to_string(n);
    closeParked(ctx, static_cast<size_t>(i), false, "Nano starts another game in it");
    return "ok";
}

// Nothing named (Nano went before it could): the launch's own kind. A program's trouble says more than either.
std::string LaunchModule::failedKind(Context& ctx, const std::string& kind) const {
    if (programs::isTrouble(kind)) return kind;
    const std::string named = ctx.store().get(kKeyLaunchNextKind);
    return named.empty() ? kind : named;
}

// The home that starts next says "The app did not start" or "The game did not start", or what is wrong with
// the program.
void LaunchModule::launchFailedNotice(Context& ctx, const std::string& kind) {
    writeNanoNotice(ctx, "launch_failed", kind == "app" || programs::isTrouble(kind) ? kind : "");
}

// The program's last words are in game.log between everything else that ran (CU-ARCD-APPS-PM-2).
void LaunchModule::logEnd(Context& ctx, const Active& a) {
    if (!logsReason(a.end)) return;
    ctx.log(a.spec.definition + " ended by itself after " + std::to_string(a.end.ran) + " ms (" +
            howEnded(a.end.status) + ")" + (a.end.neverDrew ? ", without a frame" : "") + ", its last lines:");
    for (const std::string& line : lastLines(logSince(ctx.path(kGameLog), a.gameLogAt, kEndLogBytes))) {
        ctx.log("  | " + line);
    }
}

// A launch from the home refused before it began: Nano's menu has ended by then and nobody there reads the
// answer, so the notice says it. Returns `reply`.
std::string LaunchModule::refuseLaunch(Context& ctx, const std::string& kind, const std::string& reply) {
    launchFailedNotice(ctx, failedKind(ctx, kind));
    if (!ctx.store().get(kKeyLaunchNextKind).empty()) ctx.store().set(kKeyLaunchNextKind, "");
    return reply;
}

void LaunchModule::failStart(Context& ctx, const std::string& why, bool say) {
    // Nano went before the start: it reads no answer.
    if (say) launchFailedNotice(ctx, failedKind(ctx, a_.trouble.empty() ? a_.spec.kind : a_.trouble));
    if (!ctx.store().get(kKeyLaunchNextKind).empty()) ctx.store().set(kKeyLaunchNextKind, "");
    ctx.kmsg("launch of " + a_.spec.definition + " failed: " + why);
    answer(ctx, "error:" + why);
    closeChannel(ctx);
    releaseLease(ctx, &a_);
    if (a_.hasCgroup) {
        std::string err;
        tree_.kill(tree_.launchDir(a_.n), &err);
        dropCgroup(ctx, a_);
    }
    dropPrograms(ctx, &a_);
    clearKeys(ctx);
    phase_ = Phase::Idle;
    a_ = Active();
    updatePorts(ctx);
    nanoBack(ctx);
}

void LaunchModule::onLaunchReady(Context& ctx) {
    if (phase_ != Phase::WaitingForNano) {
        nanoBack(ctx);   // nothing to start: Nano must not stay held
        return;
    }
    ctx.cancelTimer(kTimerNanoExit);
    if (a_.resume) {
        if (canComeBack(a_)) {
            resumeLaunch(ctx);
        } else {
            startInsteadOfResume(ctx);
        }
        return;
    }
    if (a_.replaceN > 0 && parkedIndex(a_.replaceN) >= 0) {
        // The parked launch's ladder still runs: Nano stays down, and the launch starts at its end.
        phase_ = Phase::WaitingForReplace;
        ctx.log("Nano has gone; the launch of " + a_.spec.definition + " waits for parked launch " +
                std::to_string(a_.replaceN) + " to end");
        return;
    }
    a_.replaceN = 0;
    ctx.cancelTimer(kTimerReplace);
    startLaunch(ctx);
}

void LaunchModule::startLaunch(Context& ctx) {
    if (!a_.filesReady) {
        a_.filesReady = true;
        const GameInfo game = gameInfoOf(a_.spec);
        if (!ctx.launchFilesReady(game)) {
            phase_ = Phase::WaitingForFiles;
            ctx.log("the launch of " + a_.spec.definition + " waits for its files");
            ctx.prepareLaunchFiles(game);   // onLaunchFiles may run inside it
            return;
        }
    }
    phase_ = Phase::Starting;
    a_.n = nextN_++;
    std::string err;
    if (cgroupOk_) {
        if (!tree_.makeLaunch(a_.n, kDropsRoot, kNanoUid, kNanoGid, &err)) {
            failStart(ctx, "cgroup: " + err);
            return;
        }
        a_.hasCgroup = true;
    }
    setGameKeys(ctx);
    a_.withStage = stageInstalled(ctx);
    ctx.launchScreen(a_.spec.output);
    // Nano has let go of the card: a module may take it for this launch's children now (DUAL-1's
    // display leases, the main screen's for the game, the second's for the overlay).
    for (const LaunchFd& f : ctx.launchFds(gameInfoOf(a_.spec))) {
        if (f.to == LaunchFd::To::Game) a_.gameFd = f.fd;
        if (f.to == LaunchFd::To::Overlay) a_.overlayFd = f.fd;
    }
    if (!a_.withStage && a_.spec.display == "wayland") {
        failStart(ctx, "a wayland definition needs thimsy-stage");
        return;
    }
    decideKeep(ctx);   // Keep Running: this module's own lease for the game, when it is kept
    if (a_.withStage) {
        if (!startStage(ctx, &err)) {
            failStart(ctx, err);
            return;
        }
        ctx.setTimerIn(kTimerSpawnWait, softwareGpu(ctx) ? kSpawnWaitSoftwareMs : kSpawnWaitMs);
        answer(ctx, "ok");
        return;
    }
    // The direct path: no stage in this image.
    const pid_t pid = spawnGame(ctx, -1, -1, -1, &err);
    if (pid < 0) {
        failStart(ctx, err);
        return;
    }
    phase_ = Phase::Running;
    answer(ctx, "ok");
}

void LaunchModule::onLaunchFiles(Context& ctx, const std::string& err) {
    if (phase_ != Phase::WaitingForFiles) return;
    if (err.empty()) {
        startLaunch(ctx);
        return;
    }
    failStart(ctx, err, false);   // the module has said why, which failStart's own notice would replace
}

// A parked launch comes back (section 4): Nano has gone, so the module takes master again, makes the
// game a new lease and passes it with `unpark`; the stage thaws the game, restarts the overlay and the
// rescue, and keeps the lease for the game's plane hook, which moves the game onto it. Without a lease
// the game could not draw: its stage closes it instead (its ladder thaws it), and Nano comes back.
//
// It comes back on the screen Nano is on now, not on the one it was started on: a TV may have gone or
// come while it was parked. `unpark` then names that screen, for the stage's unplug watch and for the
// hook, which draws the game for it. A TV that has gone since Nano asked leaves the game parked.
void LaunchModule::resumeLaunch(Context& ctx) {
    a_.resume = false;
    std::string why;
    bool gone = false;
    const bool leased = a_.channel >= 0 && takeLease(ctx, &a_, a_.toOutput, &why, &gone);
    if (gone) {
        ctx.kmsg("launch " + std::to_string(a_.n) + " stays behind the home: " + why);
        answer(ctx, "error:" + why);
        if (!ctx.store().get(kKeyLaunchNextKind).empty()) ctx.store().set(kKeyLaunchNextKind, "");
        const Active stays = a_;
        phase_ = Phase::Idle;
        a_ = Active();
        backToParked(ctx, stays);
        nanoBack(ctx);   // on the screen that is left
        return;
    }
    phase_ = Phase::Running;
    ctx.launchScreen(a_.toOutput);
    setGameKeys(ctx);
    restoreOom(ctx, &a_);
    const bool moved = a_.toOutput != a_.spec.output;
    if (a_.channel < 0) {
        why = "its stage is gone";
    } else if (!leased) {
        why = "no display lease: " + why;
    } else {
        // Before the unpark: the overlay it starts reads launch.json.
        if (moved) moveSpec(&a_.spec, a_.toOutput);
        writeSpecBack(ctx);
        const std::string screen =
            " " + (a_.toOutput.empty() ? std::string("-") : a_.toOutput) + " " + std::to_string(a_.toRotation);
        if (!sendPacket(a_.channel, "unpark" + (moved ? screen : std::string()), a_.leaseFd))
            why = std::string("the launch channel took no unpark: ") + strerror(errno);
    }
    if (!why.empty()) {
        ctx.kmsg("resume of launch " + std::to_string(a_.n) + " failed (" + why + "): it is closed");
        answer(ctx, "error:" + why);
        a_.switchFailed = true;
        releaseLease(ctx, &a_);
        closeActive(ctx, why);
        return;
    }
    a_.gameFd = a_.leaseFd;
    answer(ctx, "ok");
    ctx.kmsg("launch " + std::to_string(a_.n) + " (" + a_.spec.definition + ") resumed on " +
             std::string(kms::kLeaseCardPath) + "'s new lease");
}

bool LaunchModule::startStage(Context& ctx, std::string* err) {
    int fds[2] = {-1, -1};
    const bool paired = gChannelPair ? gChannelPair(fds) : socketPair(fds);
    if (!paired) return fail(err, std::string("socketpair: ") + strerror(errno));
    SpawnSpec s;
    s.argv = stageArgv(ctx.tool(kStageBin), a_.spec, a_.hasCgroup ? tree_.gameDir(a_.n) : std::string(),
                       ctx.path(kLaunchJson), ctx.fakeHw() ? ctx.path("/sys") : std::string());
    s.env = {"THIMSY_LAUNCH_ID=" + std::to_string(a_.n), "THIMSY_LAUNCH_KIND=" + a_.spec.kind, "THIMSY_LAUNCH_FD=3",
             std::string("THIMSY_LAUNCH_CGROUP=") +
                 (a_.hasCgroup ? std::string(kCgroupMount) + "/thimsy/launch-" + std::to_string(a_.n) : "")};
    // The overlay and the rescue screen are Nano's too.
    for (const std::string& kv : nanoHomeEnvironment(ctx.path(""))) s.env.push_back(kv);
    // The overlay's Nano draws with the pack's driver too and has only what the stage passes on.
    for (const std::string& kv : ctx.gpuEnvironment()) s.env.push_back(kv);
    s.logFile = ctx.path(kStageLog);
    s.newSession = true;
    ChildSetup cs;
    if (a_.overlayFd >= 0) {
        // The overlay's lease: the stage keeps it and gives it to each overlay it starts.
        s.argv.push_back("--lease-fd");
        s.argv.push_back(std::to_string(kStageLeaseFd));
        cs.keepFd = a_.overlayFd;
        cs.keepAs = kStageLeaseFd;
    }
    if (a_.hasCgroup) cs.procsPath = tree_.stageDir(a_.n) + "/cgroup.procs";
    cs.rtprio = kStageRtprio;
    cs.rtprioRequired = false;
    cs.channelFd = fds[1];
    ctx.launchJail(&cs.jailMask, &cs.jailDirs);   // the overlay's Nano and every helper inherit it
    cs.dropUser = kDropsRoot && !ctx.fakeHw();
    if (cs.dropUser) {
        std::vector<std::string> missing;
        cs.creds = nanoCreds(readAccounts(ctx.path("")), nanoGroupNames(), stageLimits(), &missing);
        logMissingGroups(ctx, missing);
    }
    s.preExec = childSetup(cs);
    Context* c = &ctx;
    const pid_t pid = ctx.spawn(s, [this, c](pid_t p, int st) { stageExited(*c, p, st); });
    close(fds[1]);   // the stage has its copy as fd 3
    if (pid <= 0) {
        close(fds[0]);
        return fail(err, "cannot start thimsy-stage");
    }
    a_.stagePid = pid;
    a_.channel = fds[0];
    if (!ctx.watchFd(a_.channel, kFdChannel)) ctx.log("the launch channel is not watched: the stage's spawn will not be seen");
    ctx.store().set(kKeyStagePid, std::to_string(pid));
    ctx.kmsg("launch " + std::to_string(a_.n) + ": stage " + std::to_string(pid) + " for " + a_.spec.definition);
    return true;
}

pid_t LaunchModule::spawnGame(Context& ctx, int inFd, int outFd, int errFd, std::string* err) {
    const GameInfo game = gameInfoOf(a_.spec);
    const Env sessionEnv = ctx.gameEnvironment(game);   // this module's own 4.2 variables included
    SpawnSpec s;
    s.argv = a_.spec.argv;
    s.env = mergeGameEnvironment(a_.spec, sessionEnv);
    s.logFile = ctx.path(kGameLog);
    // game.log is in Nano's own folder, where the game (as nano) may have removed it: made again as
    // the folder owner's first, so root's open in the child never makes a file of its own there.
    s.logMustExist = ctx.giveNanoLog("game.log");
    a_.gameLogAt = logSize(s.logFile);
    s.newSession = true;   // its own session and process group: the session's quit-game reaches it
    ChildSetup cs;
    if (a_.gameFd >= 0) {
        // The game's display lease (DUAL-1): the plane hook's open() gives it for /dev/dri/card*.
        setEntry(&s.env, kLaunchFdEnv, std::to_string(kLaunchFdNumber));
        cs.keepFd = a_.gameFd;
        cs.keepAs = kLaunchFdNumber;
    }
    if (a_.hasCgroup) cs.procsPath = tree_.gameDir(a_.n) + "/cgroup.procs";
    cs.rtprio = kGameRtprio;
    cs.rtprioRequired = true;
    cs.inFd = inFd;
    cs.outFd = outFd;
    cs.errFd = errFd;
    cs.cwd = a_.spec.cwd.empty() ? std::string() : ctx.path(a_.spec.cwd);
    ctx.launchJail(&cs.jailMask, &cs.jailDirs);
    cs.dropUser = kDropsRoot && !ctx.fakeHw();
    if (cs.dropUser) {
        std::vector<std::string> missing;
        if (!launchCreds(readAccounts(ctx.path("")), a_.spec.kind, &cs.creds, &missing)) {
            fail(err, "no user for a launch of kind \"" + a_.spec.kind + "\"");
            return -1;
        }
        logMissingGroups(ctx, missing);
        cs.userName = cs.creds.uid == kAppUid ? "app" : "game";
    }
    dropPrograms(ctx, &a_);   // the game before this one's, whose last process has gone
    a_.trouble = ctx.mountPrograms(a_.spec.argv, &a_.programs);
    if (!a_.trouble.empty()) {
        fail(err, a_.trouble);
        return -1;
    }
    if (cs.dropUser) {
        cs.programs = a_.programs;
        cs.views = prepareViews(ctx, err);
        if (!cs.views) return -1;
    }
    s.preExec = childSetup(cs);
    if (a_.spec.kind == "port") {
        a_.ranPort = true;   // for the whole launch, whatever its next game is
        updatePorts(ctx);
    }
    Context* c = &ctx;
    const pid_t pid = ctx.spawn(s, [this, c](pid_t p, int st) { gameExited(*c, p, st); });
    if (a_.programs) a_.programs->dropMounts();   // the child's now
    if (pid <= 0) {
        fail(err, "cannot start " + a_.spec.argv[0]);
        return -1;
    }
    // Before the stage hears of the game: it takes a game whose cgroup is empty for one that has ended,
    // and the child joins only after its mounts (childSetup). The child's own join stays, for a move
    // that fails here.
    if (a_.hasCgroup && !CgroupTree::moveIn(tree_.gameDir(a_.n), pid) && errno != ESRCH) {
        ctx.log("the game " + std::to_string(pid) + " is not in its cgroup yet: " + strerror(errno));
    }
    a_.gamePid = pid;
    a_.gameSpawned = true;
    a_.end = ProgramEnd();
    a_.gameSince = ctx.now();
    ctx.store().set(kKeyGamePid, std::to_string(pid));
    ctx.kmsg("launch " + std::to_string(a_.n) + ": game " + std::to_string(pid) + " (" + a_.spec.argv[0] + ")" +
             (cs.dropUser ? std::string(" as ") + cs.userName : std::string()) +
             (a_.spec.kind == "port" && cs.dropUser ? " with uinput" : ""));
    return pid;
}

// The files the launch sees (ROOT-ORDERS-2); null with *err when it must not start.
std::shared_ptr<PreparedViews> LaunchModule::prepareViews(Context& ctx, std::string* err) {
    LaunchViewPlan plan;
    if (!planLaunchViews(a_.spec.kind, a_.spec.definition, a_.spec.userDefinition, &plan)) {
        fail(err, "no files for a launch of kind \"" + a_.spec.kind + "\"");
        return nullptr;
    }
    plan.emulatorHome = a_.spec.userHome;
    plan.coverSystem = ctx.sysfs().exists(programs::kListFile);
    std::string mounts;
    if (!readFile("/proc/self/mountinfo", &mounts)) {
        fail(err, "/proc/self/mountinfo cannot be read");
        return nullptr;
    }
    if (!mountSys_) {
        mountSys_ = makeRealMountSys();
        viewNs_.reset(new ViewNamespaces(*mountSys_));
    }
    ViewContext vc{realViewSys(), *mountSys_, *viewNs_, parseMountInfo(mounts), ctx.path(kPrivateStageDir),
                   [&ctx](const std::string& line) { ctx.log(line); }};
    return prepareLaunchViews(vc, plan, err);
}

std::string LaunchModule::dropPrograms(Context& ctx, Active* a) {
    if (!a->programs) return "";
    const std::string trouble = ctx.programsDone(a->programs);
    a->programs.reset();
    return trouble;
}

// A parked launch has its own namespace too. One whose cgroup is not there has at least its first process's.
void LaunchModule::coverDrive(Context& ctx, const std::string& drive, bool on) {
    if (!ctx.sysfs().exists(programs::kListFile)) return;
    if (ctx.fakeHw()) {
        ctx.log(std::string("covers ") + (on ? "on " : "off ") + drive);
        return;
    }
    std::vector<pid_t> pids;
    auto add = [&](const Active& a) {
        if (a.hasCgroup) {
            for (pid_t p : tree_.procs(tree_.gameDir(a.n))) pids.push_back(p);
        } else if (a.gamePid > 0) {
            pids.push_back(a.gamePid);
        }
    };
    add(a_);
    for (const Active& p : parked_) add(p);
    coverDriveOf(pids, ctx.path(drive), on);
}

// The stage is nano's and the game is not, so the stage may not signal it: it asks for the signal
// here. The process is always the one this module started and has not reaped, never one the message
// names, so the request can reach nothing else.
void LaunchModule::signalGame(Context& ctx, const Active& a, int sig) {
    if (a.gamePid <= 1) {
        ctx.log("the stage asked for " + std::string(strsignal(sig)) + ", but no game runs");
        return;
    }
    if (::kill(-a.gamePid, sig) != 0 && errno == ESRCH) ::kill(a.gamePid, sig);
}

void LaunchModule::gameEnvironment(Context& ctx, const GameInfo& game, Env& env) {
    const bool withStage = phase_ != Phase::Idle && a_.withStage;
    const Sysfs& fs = ctx.sysfs();
    overlayEnvironment(game, withStage, [&fs](const std::string& p) { return fs.exists(p); }, &env);
    // A kept game's plane hook asks its stage for the new lease after a resume (libthimsy-plane's
    // shell/retarget.c), over stage.sock.
    if (phase_ != Phase::Idle && a_.keep && withStage) env.set(kStageSockEnv, kStageSock);
}

void LaunchModule::onFdReady(Context& ctx, int fd, int id) {
    // By descriptor: a parked launch's channel keeps its watch when it comes back, and the reverse.
    (void)id;
    if (fd >= 0 && fd == psiFd_) {
        onPressure(ctx, "memory pressure (PSI)");
        return;
    }
    if (fd < 0 || fd != a_.channel) {
        const int i = parkedByChannel(fd);
        if (i >= 0) readParkedChannel(ctx, static_cast<size_t>(i));
        return;
    }
    for (int i = 0; i < 16 && a_.channel >= 0; ++i) {
        std::string text;
        std::vector<int> fds;
        const int r = recvPacket(a_.channel, &text, &fds);
        if (r == -1) return;
        if (r <= 0) {
            ctx.log("the stage closed the launch channel");
            closeChannel(ctx);
            return;
        }
        handlePacket(ctx, text, fds);
        for (int f : fds) {
            if (f >= 0) close(f);
        }
    }
}

void LaunchModule::handlePacket(Context& ctx, const std::string& text, std::vector<int>& fds) {
    const ChanIn m = parseChannel(text);
    switch (m.kind) {
        case ChanKind::Hello:
            if (m.version != kChannelVersion) {
                ctx.log("the stage speaks launch channel version " + std::to_string(m.version) + ", the session " +
                        std::to_string(kChannelVersion));
            }
            return;
        case ChanKind::Spawn: handleSpawn(ctx, m, fds); return;
        case ChanKind::Between:
            if (phase_ == Phase::Running || phase_ == Phase::Starting) {
                phase_ = Phase::Between;
                a_.gameSpawned = false;
                a_.gamePid = 0;
                if (!ctx.store().get(kKeyGamePid).empty()) ctx.store().set(kKeyGamePid, "");
                ctx.setTimerIn(kTimerStage, kStageBetweenMs);
                ctx.log("the stage is between games (a switch)");
                overlayPlanesOff(ctx);
            }
            return;
        case ChanKind::NextFailed:
            ctx.log("the stage refused next: " + m.why);
            if (phase_ == Phase::StartingNext) phase_ = Phase::Between;
            refuseNext(ctx, m.why.empty() ? "next failed" : m.why);
            return;
        case ChanKind::Signal:
            // Not when it had ended already: the stage's kill of what is left of the game.
            if (m.signal != SIGCONT && !hasEnded(a_.gamePid)) a_.end.asked = true;
            signalGame(ctx, a_, m.signal);
            return;
        case ChanKind::Closed:
            a_.stateSaved = m.saved;
            ctx.log("the stage closed the game: " + m.why + (m.saved ? ", its state saved" : ""));
            return;
        case ChanKind::Frozen:
        case ChanKind::FreezeFailed:
        case ChanKind::Thawed:
        case ChanKind::ThawFailed:
            ctx.log("a late answer from the stage: " + text);
            return;
        case ChanKind::Parked: park(ctx); return;
        case ChanKind::Unparked:
            ctx.log("launch " + std::to_string(a_.n) + " is thawed and back on the screen");
            return;
        case ChanKind::UnparkFailed:
            // The stage could not thaw it: it cannot come back, so it is closed (its ladder thaws).
            ctx.kmsg("launch " + std::to_string(a_.n) + " could not be thawed (" + m.why + "): it is closed");
            closeActive(ctx, "unpark failed");
            return;
        case ChanKind::Invalid:
            ctx.log("the stage sent a bad message: " + m.why);
            return;
    }
}

void LaunchModule::handleSpawn(Context& ctx, const ChanIn& m, std::vector<int>& fds) {
    const bool isNext = phase_ == Phase::StartingNext;
    if ((phase_ != Phase::Starting && !isNext) || a_.gameSpawned) {
        sendPacket(a_.channel, "spawn-failed one game per launch");
        return;
    }
    if (fds.size() != m.names.size()) {
        sendPacket(a_.channel, "spawn-failed " + std::to_string(m.names.size()) + " names, " +
                                   std::to_string(fds.size()) + " descriptors");
        return;
    }
    int in = -1, out = -1, err = -1;
    for (size_t i = 0; i < m.names.size(); ++i) {
        if (m.names[i] == "stdin") in = fds[i];
        if (m.names[i] == "stdout") out = fds[i];
        if (m.names[i] == "stderr") err = fds[i];
    }
    if (isNext) {
        a_.spec = a_.nextSpec;
        a_.stateSaved = false;   // the game before it wrote its own state, not this one's
        setGameKeys(ctx);   // its package too: Keep Running is asked per app, not per launch
        ctx.launchScreen(a_.spec.output);
    }
    std::string why;
    const pid_t pid = spawnGame(ctx, in, out, err, &why);
    if (pid < 0) {
        sendPacket(a_.channel, "spawn-failed " + why);
        ctx.log("the stage's game did not start: " + why);
        if (isNext) answerNext(ctx, "error:" + why);
        a_.nextPending = false;
        return;   // the stage decides: it exits (status 4 for a switch), and the launch ends
    }
    ctx.cancelTimer(kTimerSpawnWait);
    ctx.cancelTimer(kTimerStage);
    phase_ = Phase::Running;
    a_.nextPending = false;
    // The pidfd: the stage watches the game with it (the session is the parent and reaps it).
    int pidfd = pidfdOpen(pid);
    if (!sendPacket(a_.channel, "spawned " + std::to_string(pid), pidfd)) {
        ctx.log("cannot tell the stage the game's pid: " + std::string(strerror(errno)));
    }
    closeFd(&pidfd);
    if (isNext) answerNext(ctx, "ok");
}

LaunchModule::Answer LaunchModule::waitSleepAnswer(Context& ctx, ChanKind ok, ChanKind failed) {
    // Bounded (kSleepAnswerMs): a sleep step must stay under a second (core/Module.h).
    const Ms until = realNow() + kSleepAnswerMs;
    while (a_.channel >= 0) {
        const Ms left = until - realNow();
        if (left <= 0) break;
        struct pollfd p;
        p.fd = a_.channel;
        p.events = POLLIN;
        p.revents = 0;
        const int r = poll(&p, 1, static_cast<int>(left));
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        std::string text;
        std::vector<int> fds;
        const int got = recvPacket(a_.channel, &text, &fds);
        if (got == -1) continue;
        if (got <= 0) {
            ctx.log("the stage closed the launch channel");
            closeChannel(ctx);
            break;
        }
        const ChanIn m = parseChannel(text);
        if (m.kind == ok || m.kind == failed) {
            for (int f : fds) close(f);
            if (m.kind == failed) ctx.log("the stage: " + text);
            return m.kind == ok ? Answer::Ok : Answer::Failed;
        }
        handlePacket(ctx, text, fds);
        for (int f : fds) close(f);
    }
    return Answer::None;
}

void LaunchModule::onSleepStep(Context& ctx, SleepPhase phase, const std::string& id) {
    if (phase_ == Phase::StartingNext) {
        // A switch's next game was asked of the stage: its spawn is on the way, so the sleep waits
        // for it (or for the launch's end; 20 s at most, the stage's own timer) and then freezes the
        // new game as any other. In plain Between nothing is on the way: Nano's `next` is served by
        // this same loop, so waiting for it here would only run into the stage's timer. The console
        // sleeps at once and the switch goes on after the wake (CU-GROUP-PARITY-A-1).
        const Ms until = realNow() + 20000;
        while (phase_ == Phase::StartingNext && a_.channel >= 0 && realNow() < until) {
            struct pollfd pfd;
            pfd.fd = a_.channel; pfd.events = POLLIN; pfd.revents = 0;
            const Ms left = until - realNow();
            if (poll(&pfd, 1, static_cast<int>(left < 250 ? left : 250)) <= 0) continue;
            std::string text; std::vector<int> fds;
            const int got = recvPacket(a_.channel, &text, &fds);
            if (got <= 0) { if (got == 0) closeChannel(ctx); break; }
            handlePacket(ctx, text, fds);
            for (int f : fds) close(f);
        }
    }
    const bool haveGame = phase_ == Phase::Starting || phase_ == Phase::Running;
    // The old game may have gone while its freeze was answered (`between` before `frozen sleep`): the
    // stage then holds the sleep's reason for the next game, so a wake in Between thaws too.
    const bool wakeBetween = phase_ == Phase::Between && phase == SleepPhase::PostWake;
    if (!haveGame && !wakeBetween) return;
    const std::string game = a_.hasCgroup ? tree_.gameDir(a_.n) : std::string();
    std::string err;
    if (phase == SleepPhase::PreSuspend && id == "freeze") {
        a_.frozenBySession = false;
        a_.stageSilentAtFreeze = false;
        if (a_.channel >= 0 && sendPacket(a_.channel, "freeze sleep")) {
            const Answer r = waitSleepAnswer(ctx, ChanKind::Frozen, ChanKind::FreezeFailed);
            if (r == Answer::Ok) return;
            a_.stageSilentAtFreeze = r == Answer::None;
            ctx.log(r == Answer::None ? "the stage did not answer freeze sleep in 500 ms: the session freezes the game"
                                      : "the stage could not freeze the game: the session does");
        }
        if (!game.empty() && a_.gameSpawned) {
            if (tree_.freeze(game, true, &err)) {
                a_.frozenBySession = true;
            } else {
                ctx.log("freezing the game's cgroup: " + err);
            }
        }
        return;
    }
    if (phase == SleepPhase::PostWake && id == "thaw") {
        if (a_.frozenBySession) {
            if (!tree_.freeze(game, false, &err)) ctx.log("thawing the game's cgroup: " + err);
            a_.frozenBySession = false;
        }
        if (a_.channel >= 0 && sendPacket(a_.channel, "thaw sleep")) {
            const Answer r = waitSleepAnswer(ctx, ChanKind::Thawed, ChanKind::ThawFailed);
            // Failed or unanswered in 500 ms: the session thaws the cgroup itself (harmless if the
            // stage thaws it later), so a stuck stage does not keep the game frozen after the wake.
            if ((r == Answer::Failed || r == Answer::None) && !game.empty() && a_.gameSpawned &&
                !tree_.freeze(game, false, &err)) {
                ctx.log("thawing the game's cgroup: " + err);
            }
            if (r == Answer::None && a_.stageSilentAtFreeze) {
                // overlay.md 6 and 8, guard 4: a stage that answers neither is hung.
                ctx.kmsg("the stage answered neither freeze nor thaw: ending launch " + std::to_string(a_.n));
                a_.stageSilentAtFreeze = false;
                killLaunch(ctx);
                return;
            }
        }
        a_.stageSilentAtFreeze = false;
    }
}

void LaunchModule::drainChannel(Context& ctx) {
    while (a_.channel >= 0) {
        std::string text;
        std::vector<int> fds;
        if (recvPacket(a_.channel, &text, &fds) <= 0) return;   // empty, closed or an error
        handlePacket(ctx, text, fds);
        for (int f : fds) {
            if (f >= 0) close(f);
        }
    }
}

void LaunchModule::closeChannel(Context& ctx) {
    if (a_.channel < 0) return;
    ctx.unwatchFd(a_.channel);
    closeFd(&a_.channel);
}

void LaunchModule::stageExited(Context& ctx, pid_t pid, int st) {
    if (pid <= 0) return;
    if (pid != a_.stagePid) {
        // A parked launch's stage: its launch ends without Nano starting again (Nano runs).
        for (size_t i = 0; i < parked_.size(); ++i) {
            Active& p = parked_[i];
            if (p.stagePid != pid) continue;
            p.stagePid = 0;
            ctx.log("parked launch " + std::to_string(p.n) + "'s thimsy-stage " + std::to_string(pid) + " ended (" +
                    howEnded(st) + ")");
            if (p.channel >= 0) {
                ctx.unwatchFd(p.channel);
                closeFd(&p.channel);
            }
            // A frozen game with no stage left would stay frozen forever: it goes with its stage.
            CgroupEvents ev;
            const bool populated = p.hasCgroup && tree_.events(tree_.launchDir(p.n), &ev) && ev.populated;
            if (p.gamePid > 0 || populated) killParked(ctx, i, "its stage ended");
            checkParked(ctx);
            return;
        }
        return;
    }
    a_.stagePid = 0;
    if (ctx.store().get(kKeyStagePid) == std::to_string(pid)) ctx.store().set(kKeyStagePid, "");
    ctx.log("thimsy-stage " + std::to_string(pid) + " ended (" + howEnded(st) + ")");
    // What the stage sent before it exited and is still queued (its `closed <how>`, parity-07): the
    // channel's readiness and the stage's SIGCHLD come from one epoll_wait in no set order.
    const int n = a_.n;
    drainChannel(ctx);
    if (phase_ == Phase::Idle || a_.n != n) return;   // never parked by it: park() keeps nothing without a stage
    if (WIFEXITED(st) && WEXITSTATUS(st) == 4) a_.switchFailed = true;
    if (WIFEXITED(st) && WEXITSTATUS(st) == 5) a_.end.neverDrew = true;
    answerNext(ctx, "error:the stage ended");
    a_.nextPending = false;
    closeChannel(ctx);
    if (phase_ == Phase::Ending) {
        checkEnded(ctx);
    } else {
        endLaunch(ctx, "the stage ended");
    }
}

void LaunchModule::gameExited(Context& ctx, pid_t pid, int st) {
    if (pid <= 0) return;
    if (pid != a_.gamePid) {
        for (size_t i = 0; i < parked_.size(); ++i) {
            Active& p = parked_[i];
            if (p.gamePid != pid) continue;
            p.gamePid = 0;
            ctx.log("parked launch " + std::to_string(p.n) + "'s game " + std::to_string(pid) + " ended (" +
                    howEnded(st) + ")");
            // Its stage sees the cgroup empty and exits; the launch is reaped then. Until it has, there is
            // nothing to bring back: a launch of the app waits for the end and starts it anew.
            if (p.channel >= 0) sendPacket(p.channel, exitedMessage(pid, st));
            if (!p.closing) {
                p.closing = true;
                publishParked(ctx);
            }
            checkParked(ctx);
            return;
        }
        return;
    }
    a_.gamePid = 0;
    a_.end.ended = true;
    a_.end.status = st;
    a_.end.ran = ctx.now() - a_.gameSince;
    // The session ended the launch, unless that was the stage's word that this program had ended.
    if (phase_ == Phase::Ending && !a_.end.neverDrew) a_.end.asked = true;
    if (ctx.store().get(kKeyGameClosing) == "1") a_.end.asked = true;
    if (ctx.store().get(kKeyGamePid) == std::to_string(pid)) ctx.store().set(kKeyGamePid, "");
    ctx.log("the game " + std::to_string(pid) + " ended (" + howEnded(st) + ")");
    // Before the stage knows: what it shows between two games, and the next game, light the panel by a
    // plain mode set. Not while another process of the game's may still draw.
    CgroupEvents ev;
    if (!(a_.hasCgroup && tree_.events(tree_.gameDir(a_.n), &ev) && ev.populated)) uprightPlanes(ctx);
    if (a_.channel >= 0) sendPacket(a_.channel, exitedMessage(pid, st));
    if (phase_ == Phase::Ending) {
        checkEnded(ctx);
    } else if (!a_.withStage) {
        endLaunch(ctx, "the game ended");
    } else if (phase_ == Phase::Running) {
        // The stage ends the launch: it kills the game's cgroup and exits, or says `between`.
        ctx.setTimerIn(kTimerStage, kStageEndMs);
    }
}

// The session closes the game (a power-off or reboot): the stage's close ladder (STAGE-2, W40-D1).
// Only a launch the stage runs and whose channel is open (*running); otherwise the session signals the
// game itself.
Ms LaunchModule::closeGame(Context& ctx, bool now, bool* running) {
    // Keep Running (section 7): every parked launch closes by its own ladder beside the active one, in
    // parallel, so the wait is the longest ladder's. `close` thaws it first (the stage's dropHolds).
    Ms wait = 0;
    const auto waitFor = [&wait, now](const Spec& s) {
        wait = std::max(wait, now ? kStageCloseNowWaitMs : stageCloseWaitMs(s.closeGraceMs));
    };
    size_t closed = 0;
    then_ = Then();   // nothing starts after this
    // Nano has not gone yet: the launch it asked for does not start, and an app on its way back to the
    // screen closes with the other parked ones.
    if (phase_ == Phase::WaitingForNano) dropWaiting(ctx, "the session closes everything");
    if (phase_ == Phase::WaitingForReplace || phase_ == Phase::WaitingForFiles) {
        // The launch that waits for a parked one's ladder, or for its files, does not start any more; the
        // ladder goes on.
        answer(ctx, "error:the session closes everything");
        ctx.cancelTimer(kTimerReplace);
        phase_ = Phase::Idle;
        a_ = Active();
        nanoBack(ctx);
    }
    for (size_t i = 0; i < parked_.size(); ++i) {
        waitFor(parked_[i].spec);
        // One that closes already (a launch replaces it, or Nano asked) is only waited for: it may be saving.
        if (parked_[i].closing && !now) continue;
        closeParked(ctx, i, now, now ? "the session closes everything now" : "power-off or reboot");
        ++closed;
    }
    if (closed > 0) {
        ctx.log("power: closing " + std::to_string(closed) + " parked launch(es)");
    }
    if (phase_ != Phase::Starting && phase_ != Phase::Running && phase_ != Phase::Between &&
        phase_ != Phase::StartingNext)
        return wait;
    a_.end.asked = true;
    if (!a_.withStage || a_.stagePid <= 0 || a_.channel < 0) return wait;
    const char* verb = now ? kCloseNowVerb : savesAtPowerOff(ctx) ? kCloseSaveVerb : kCloseVerb;
    if (!sendPacket(a_.channel, verb)) {
        ctx.log(std::string("the launch channel took no \"") + verb + "\": the session closes the game itself");
        return wait;
    }
    if (running) *running = true;
    ctx.log(std::string("asked the stage to ") + verb + " launch " + std::to_string(a_.n));
    waitFor(a_.spec);
    if (phase_ == Phase::StartingNext) waitFor(a_.nextSpec);   // the stage may have the next game already
    return wait;
}

void LaunchModule::killLaunch(Context& ctx) { killLaunchOf(ctx, a_); }

void LaunchModule::killLaunchOf(Context& ctx, const Active& a) {
    std::string err;
    if (a.hasCgroup && tree_.kill(tree_.launchDir(a.n), &err)) {
        ctx.log("cgroup.kill on launch-" + std::to_string(a.n));
        if (!ctx.fakeHw()) return;   // the fake tree kills nothing: the groups below do
    } else if (a.hasCgroup) {
        // Before 5.14 there is no cgroup.kill: each process the cgroups list. A frozen process
        // takes SIGKILL too.
        ctx.log("cgroup.kill: " + err + "; killing the launch's processes one by one");
        for (const std::string& d : {tree_.gameDir(a.n), tree_.stageDir(a.n), tree_.launchDir(a.n)}) {
            for (pid_t p : tree_.procs(d)) ::kill(p, SIGKILL);
        }
    }
    // The groups too (each was started in its own session); a no-op when they are gone.
    if (a.gamePid > 1) ::kill(-a.gamePid, SIGKILL);
    if (a.stagePid > 1) ::kill(-a.stagePid, SIGKILL);
}

void LaunchModule::endLaunch(Context& ctx, const std::string& why) {
    if (phase_ == Phase::Idle || phase_ == Phase::Ending || phase_ == Phase::WaitingForNano ||
        phase_ == Phase::WaitingForReplace || phase_ == Phase::WaitingForFiles)
        return;
    ctx.log("launch " + std::to_string(a_.n) + " ends: " + why);
    // Its game never ran and Nano has long gone, so the home says it did not start. Not for a power-off.
    if (phase_ == Phase::Starting && ctx.store().get(kKeyShutdownStarted) != "1") a_.switchFailed = true;
    phase_ = Phase::Ending;
    ctx.cancelTimer(kTimerSpawnWait);
    ctx.cancelTimer(kTimerStage);
    answer(ctx, "error:" + why);   // only when the stage ended before the request was answered
    answerNext(ctx, "error:" + why);
    a_.nextPending = false;
    killLaunch(ctx);
    a_.endingSince = ctx.now();
    checkEnded(ctx);
}

void LaunchModule::checkEnded(Context& ctx) {
    if (phase_ != Phase::Ending) return;
    bool empty = a_.gamePid == 0 && a_.stagePid == 0;
    if (empty && a_.hasCgroup) {
        CgroupEvents ev;
        // A cgroup that cannot be read has gone (as in checkParked): Nano does not wait for it forever.
        empty = !tree_.events(tree_.launchDir(a_.n), &ev) || !ev.populated;
    }
    if (empty) {
        ctx.cancelTimer(kTimerReap);
        finishLaunch(ctx);
        return;
    }
    const Ms waited = ctx.now() - a_.endingSince;
    if (waited >= kReapWarnMs && !a_.warnedSlow) {
        a_.warnedSlow = true;
        std::string pids;
        if (a_.hasCgroup) {
            for (const std::string& d : {tree_.gameDir(a_.n), tree_.stageDir(a_.n)}) {
                for (pid_t p : tree_.procs(d)) pids += " " + std::to_string(p) + " (" + cmdline(p) + ")";
            }
        }
        // overlay.md 8, "Game is unkillable": the home waits for the game's fd to close; OA-17's
        // forced reboot (the long power hold) is the way out.
        ctx.kmsg("launch " + std::to_string(a_.n) + " still has processes after 10 s:" +
                 (pids.empty() ? std::string(" (unknown)") : pids) + "; Nano waits for them");
        killLaunch(ctx);
    }
    ctx.setTimerIn(kTimerReap, waited >= kReapWarnMs ? kReapSlowPollMs : kReapPollMs);
}

void LaunchModule::finishLaunch(Context& ctx) {
    closeChannel(ctx);
    if (a_.lessee == 0) uprightPlanes(ctx);   // every process is gone now; with a lease, releaseLease does it
    releaseLease(ctx, &a_);
    if (a_.hasCgroup) {
        dropCgroup(ctx, a_);
    }
    clearKeys(ctx);
    const Then then = then_;
    then_ = Then();
    if (!then.on) recordQuickResume(ctx);   // a switch's next game keeps the prime its launch set
    ctx.kmsg("launch " + std::to_string(a_.n) + " ended");
    logEnd(ctx, a_);
    // A program that could not be mounted, or proved damaged as it ran: the user has to know which. Not at a
    // power-off, where nobody reads it before the next start.
    std::string trouble = dropPrograms(ctx, &a_);
    if (!a_.trouble.empty()) trouble = a_.trouble;
    if (ctx.store().get(kKeyShutdownStarted) == "1") trouble.clear();
    // A failed switch started nothing: what it was for is Nano's word. A program that ended is what it is.
    const bool notice = a_.switchFailed || !trouble.empty() || didNotStart(a_.end);
    std::string kind = a_.switchFailed ? failedKind(ctx, a_.spec.kind) : a_.spec.kind;
    if (!trouble.empty()) kind = trouble;
    phase_ = Phase::Idle;
    a_ = Active();
    updatePorts(ctx);
    if (then.on) {
        startThen(ctx, then);
        return;
    }
    if (notice) launchFailedNotice(ctx, kind);
    if (!ctx.store().get(kKeyLaunchNextKind).empty()) ctx.store().set(kKeyLaunchNextKind, "");
    nanoBack(ctx);
}

// Quick Resume (parity-07; CU-AUTOSAVE-OFF-2): whether this launch's game is saved at a power off.
// RetroArch's own Auto Save State is off by default, so closeGame asks for the state, and only then.
bool LaunchModule::savesAtPowerOff(Context& ctx) const {
    const ConfigStore& s = ctx.store();
    return android::nanoautostate::saveAtPowerOff(s.get(kKeyLaunchAutosave) == "1", s.get(kKeyQuickResume) != "0");
}

// Quick Resume (parity-07): Android's RootWindowContainer rule. A normal exit disarms the prime; a
// shutdown close that did not save disarms it too, so no older state is resumed. It saved only when
// RetroArch said so (the stage's `closed <how> saved`): then the prime stays armed and the record says
// its state was saved. Before launchEnded(), so the home that
// starts next never sees a stale prime.
void LaunchModule::recordQuickResume(Context& ctx) {
    ConfigStore& s = ctx.store();
    if (s.get(kKeyShutdownStarted) == "1" && a_.stateSaved && savesAtPowerOff(ctx)) {
        s.set(kKeyQrClosed, android::nanoautostate::kSavedRecord);
        ctx.log("Quick Resume: the close saved the game; the prime stays armed");
    } else {
        s.set(kKeyQrPrepared, "0");
    }
    if (!s.get(kKeyLaunchAutosave).empty()) s.set(kKeyLaunchAutosave, "");
}

void LaunchModule::clearKeys(Context& ctx) {
    ConfigStore& s = ctx.store();
    if (a_.stagePid > 0 && s.get(kKeyStagePid) == std::to_string(a_.stagePid)) s.set(kKeyStagePid, "");
    if (a_.stagePid == 0 && !s.get(kKeyStagePid).empty()) s.set(kKeyStagePid, "");
    if (a_.gamePid > 0 && s.get(kKeyGamePid) == std::to_string(a_.gamePid)) s.set(kKeyGamePid, "");
    if (!s.get(kKeyGameDefinition).empty()) s.set(kKeyGameDefinition, "");
    if (!s.get(kKeyGameKind).empty()) s.set(kKeyGameKind, "");
    if (!s.get(kKeyGameBrowser).empty()) s.set(kKeyGameBrowser, "");
    if (!s.get(kKeyGamePackage).empty()) s.set(kKeyGamePackage, "");
    // Its stage clears it, but not one that crashed or was killed: a kept game that comes back next would
    // run on under every menu.
    if (!s.get(kKeyGameClosing).empty()) s.set(kKeyGameClosing, "");
}

// The running launch's keys (padd's Chords and Router read the pids; the overlay and padd the rest):
// at a start, and again when a parked launch comes back.
void LaunchModule::setGameKeys(Context& ctx) {
    ConfigStore& s = ctx.store();
    s.set(kKeyGameDefinition, a_.spec.definition);
    if (s.get(kKeyGameKind) != a_.spec.kind) s.set(kKeyGameKind, a_.spec.kind);
    const std::string browser = a_.spec.browser ? "1" : "";
    if (s.get(kKeyGameBrowser) != browser) s.set(kKeyGameBrowser, browser);
    const auto pkg = a_.spec.extra.find("package");
    const std::string package = pkg == a_.spec.extra.end() ? std::string() : pkg->second;
    if (s.get(kKeyGamePackage) != package) s.set(kKeyGamePackage, package);
    if (a_.stagePid > 0) s.set(kKeyStagePid, std::to_string(a_.stagePid));
    if (a_.gamePid > 0) s.set(kKeyGamePid, std::to_string(a_.gamePid));
}

// ---- Keep Running in Background (parity item 19) ------------------------------------------------

// Section 4: a launch is kept, and gets this module's own lease of the panel, when its package is on
// Keep Running's list, the image keeps apps (the marker, MemTotal above the cutoff), the stage runs it
// on KMS with the plane hook (whose open() hands the game the lease), no other module leased it a
// screen (Dual Screen's kept launch is a later follow-up) and leases work on the card. Otherwise it
// runs as any launch, and going home ends it (the stage's `parked` is answered with `close`).
void LaunchModule::decideKeep(Context& ctx) {
    a_.keep = false;
    a_.keepWhy.clear();
    const auto pkgIt = a_.spec.extra.find("package");
    const std::string pkg = pkgIt == a_.spec.extra.end() ? std::string() : pkgIt->second;
    ConfigStore& store = ctx.store();
    const auto get = [&store](const std::string& key) { return store.get(key); };
    if (!keeprule::listHas(get, keeprule::kBackgroundPkgsKey, pkg)) return;   // not asked for
    std::string meminfo;
    readFile(ctx.path(kMeminfo), &meminfo);
    if (keeprule::neverKept(pkg)) {
        a_.keepWhy = "RetroArch is never kept";
    } else if (!keepRunningHere(ctx.sysfs().exists(kKeepRunningMarker), meminfo)) {
        a_.keepWhy = "Keep Running is not in this image or this is a low-memory device";
    } else if (!a_.withStage || a_.spec.display != "kms" || a_.spec.hook == "none") {
        a_.keepWhy = "only a KMS game the stage runs with the plane hook can be kept";
    } else if (a_.gameFd >= 0) {
        a_.keepWhy = "it has Dual Screen's lease (a kept launch under Dual Screen is not built yet)";
    } else if (store.get(kKeyLeasesWork) != "1") {
        a_.keepWhy = "display leases do not work here";
    } else {
        std::string err;
        if (!takeLease(ctx, &a_, a_.spec.output, &err)) {
            a_.keepWhy = "no display lease: " + err;
        } else {
            a_.keep = true;
            a_.gameFd = a_.leaseFd;
            ctx.log("launch " + std::to_string(a_.n) + " (" + pkg + ") is kept running: the game gets its own lease");
            return;
        }
    }
    ctx.log("launch " + std::to_string(a_.n) + " (" + pkg + ") is not kept running: " + a_.keepWhy +
            "; going home ends it");
}

bool LaunchModule::takeLease(Context& ctx, Active* a, const std::string& asked, std::string* err, bool* gone) {
    if (!io_.open || !io_.ioctl) return fail(err, "no card access");
    dropCard(ctx);
    card_ = io_.open(ctx.path(kms::kLeaseCardPath));
    if (card_ < 0) return fail(err, std::string("cannot open ") + kms::kLeaseCardPath + ": " + strerror(errno));
    kms::Card card;
    std::vector<kms::LeaseSet> sets;
    std::string output = asked;
    bool ok = kms::setMaster(card_, io_.ioctl, err) && kms::readCard(card_, io_.ioctl, &card, err);
    if (ok && output.empty()) {
        // The launch's default output: the built-in screen, whatever else is plugged in; else a connected
        // one, else the first.
        int best = -1;
        for (const kms::Connector& c : card.connectors) {
            const int rank = !c.connected ? 0 : launch::builtInConnector(c.name) ? 2 : 1;
            if (rank <= best) continue;
            best = rank;
            output = c.name;
        }
        if (output.empty()) ok = fail(err, "the card has no connector");
    } else if (ok && gone != nullptr) {
        const kms::Connector* c = card.connector(output);
        *gone = c == nullptr || !c->connected;
        if (*gone) ok = fail(err, output + " is not connected any more");
    }
    ok = ok && kms::planLeases(card, {output}, &sets, err);
    if (ok) {
        a->leaseFd = kms::createLease(card_, io_.ioctl, sets[0].objects(), &a->lessee, err);
        ok = a->leaseFd >= 0;
    }
    if (!ok) {
        a->leaseFd = -1;
        a->lessee = 0;
        dropCard(ctx);
        return false;
    }
    ctx.log("launch " + std::to_string(a->n) + ": " + sets[0].connector + " leased to the game (lessee " +
            std::to_string(a->lessee) + ")");
    return true;
}

// Revokes the launch's lease, puts upright what its program left turned (a parked one still has its
// picture on the plane), drops master and closes the card, so Nano can take it.
void LaunchModule::releaseLease(Context& ctx, Active* a) {
    std::string err;
    if (a->lessee != 0 && card_ >= 0) {
        if (!kms::revokeLease(card_, io_.ioctl, a->lessee, &err)) ctx.log(err);
        uprightPlanes(ctx);
    }
    if (a->gameFd == a->leaseFd) a->gameFd = -1;
    if (a->leaseFd >= 0) close(a->leaseFd);
    a->leaseFd = -1;
    a->lessee = 0;
    dropCard(ctx);
}

void LaunchModule::asMaster(Context& ctx, const std::function<void()>& fn) {
    // Dual Screen's leases: its module holds the card, and does this as it gives them back.
    if (!io_.open || !io_.ioctl || a_.spec.display != "kms" || (a_.gameFd >= 0 && a_.gameFd != a_.leaseFd)) return;
    std::string err;
    const bool mine = card_ < 0;
    if (mine) {
        card_ = io_.open(ctx.path(kms::kLeaseCardPath));
        if (card_ < 0) return;   // no card here
        if (!kms::setMaster(card_, io_.ioctl, &err)) {
            ctx.log("the display's planes are not looked at: " + err);
            close(card_);
            card_ = -1;
            return;
        }
    }
    fn();
    if (mine) dropCard(ctx);
}

void LaunchModule::uprightPlanes(Context& ctx) {
    asMaster(ctx, [&] {
        std::string err;
        std::vector<uint32_t> planes;
        if (!kms::uprightPlanes(card_, io_.ioctl, &planes, &err)) ctx.log(err);
        for (uint32_t id : planes) ctx.log("plane " + std::to_string(id) + " was left turned: off and upright again");
    });
}

void LaunchModule::overlayPlanesOff(Context& ctx) {
    asMaster(ctx, [&] {
        std::string err;
        std::vector<uint32_t> planes;
        if (!kms::overlayPlanesOff(card_, io_.ioctl, &planes, &err)) ctx.log(err);
        for (uint32_t id : planes) ctx.log("plane " + std::to_string(id) + " still showed the launcher: off");
    });
}

void LaunchModule::screensOff(Context& ctx) {
    asMaster(ctx, [&] {
        overlayPlanesOff(ctx);   // first: a driver may refuse to turn a CRTC off under one
        std::string err;
        kms::Card card;
        if (!kms::readCard(card_, io_.ioctl, &card, &err)) {
            ctx.log(err);
            return;
        }
        for (uint32_t id : card.crtcs) {
            bool lit = false;
            if (!kms::crtcLit(card_, io_.ioctl, id, &lit, &err) ||
                (lit && !kms::crtcOff(card_, io_.ioctl, id, &err)))
                ctx.log(err);
        }
    });
}

void LaunchModule::dropCard(Context& ctx) {
    if (card_ < 0) return;
    std::string err;
    if (!kms::dropMaster(card_, io_.ioctl, &err)) ctx.log(err);
    close(card_);
    card_ = -1;
}

// The stage froze the active launch for the home (its overlay's park). Kept: it stays, parked; its
// lease is revoked and master dropped before Nano comes back, as at a launch's end. Not kept (or not
// running yet): its stage closes it (the close thaws it), and the launch ends as any does.
void LaunchModule::park(Context& ctx) {
    // Read by stageExited's drain: the stage reported the park and died. Nothing could thaw the game any
    // more, so it is not kept; stageExited ends the launch (or starts the next one) itself.
    if (a_.stagePid <= 0) {
        ctx.log("launch " + std::to_string(a_.n) + " cannot stay behind the home: its stage has ended");
        return;
    }
    // A game switch may have put another app in the launch since it was started: the list is asked again.
    if (a_.keep) {
        ConfigStore& store = ctx.store();
        const auto pkg = a_.spec.extra.find("package");
        const auto get = [&store](const std::string& key) { return store.get(key); };
        if (pkg == a_.spec.extra.end() || keeprule::neverKept(pkg->second) ||
            !keeprule::listHas(get, keeprule::kBackgroundPkgsKey, pkg->second)) {
            a_.keep = false;
            a_.keepWhy = "the game it was switched to is not on Keep Running's list";
        } else if (a_.spec.display != "kms" || a_.spec.hook == "none") {
            a_.keep = false;   // decideKeep's rule: without the plane hook it never gets the new lease
            a_.keepWhy = "the game it was switched to runs without the plane hook";
        }
    }
    if (phase_ != Phase::Running || !a_.keep) {
        const std::string why = phase_ != Phase::Running ? std::string("it is not running yet")
                                : a_.keepWhy.empty()     ? std::string("Keep Running is off for it")
                                                         : a_.keepWhy;
        ctx.log("launch " + std::to_string(a_.n) + " cannot stay behind the home (" + why + "): its stage closes it");
        closeActive(ctx, "a park that cannot be kept");
        return;
    }
    saveOom(ctx, &a_);
    releaseLease(ctx, &a_);
    clearKeys(ctx);
    ctx.cancelTimer(kTimerSpawnWait);
    ctx.cancelTimer(kTimerStage);
    a_.parkedAt = ctx.now();
    a_.answered = true;
    const int n = a_.n;
    const std::string def = a_.spec.definition;
    parked_.push_back(a_);
    a_ = Active();
    phase_ = Phase::Idle;
    publishParked(ctx);
    watchPressure(ctx);
    ctx.kmsg("launch " + std::to_string(n) + " (" + def + ") parked behind the home: " +
             std::to_string(parked_.size()) + " parked");
    if (then_.on) {   // a switch: the next app takes the screen instead of Nano
        const Then then = then_;
        then_ = Then();
        startThen(ctx, then);
        return;
    }
    nanoBack(ctx);
}

// Each of the game's processes at oom_score_adj 900 while it is parked (Android's lowest cached-app
// adj), the value before put back at the resume.
void LaunchModule::saveOom(Context& ctx, Active* a) {
    a->oomSaved.clear();
    if (!a->hasCgroup) return;
    for (pid_t pid : tree_.procs(tree_.gameDir(a->n))) {
        const std::string path = ctx.path("/proc/" + std::to_string(pid) + "/oom_score_adj");
        std::string old;
        if (!readFile(path, &old)) continue;
        while (!old.empty() && (old.back() == '\n' || old.back() == ' ')) old.pop_back();
        if (!writeProc(path, std::to_string(kParkedOomAdj))) continue;
        a->oomSaved.emplace_back(pid, old);
    }
}

void LaunchModule::restoreOom(Context& ctx, Active* a) {
    for (const auto& pv : a->oomSaved) {
        const std::string path = ctx.path("/proc/" + std::to_string(pv.first) + "/oom_score_adj");
        if (!writeProc(path, pv.second)) ctx.log("oom_score_adj of " + std::to_string(pv.first) + " not restored");
    }
    a->oomSaved.clear();
}

int LaunchModule::parkedIndex(int n) const {
    for (size_t i = 0; i < parked_.size(); ++i) {
        if (parked_[i].n == n) return static_cast<int>(i);
    }
    return -1;
}

int LaunchModule::parkedByChannel(int fd) const {
    if (fd < 0) return -1;
    for (size_t i = 0; i < parked_.size(); ++i) {
        if (parked_[i].channel == fd) return static_cast<int>(i);
    }
    return -1;
}

// A parked launch's stage speaks only when it is closed or thawed: read everything, so a readable or
// hung-up channel never keeps the loop awake.
void LaunchModule::readParkedChannel(Context& ctx, size_t i) {
    for (int k = 0; k < 16 && i < parked_.size() && parked_[i].channel >= 0; ++k) {
        Active& p = parked_[i];
        std::string text;
        std::vector<int> fds;
        const int r = recvPacket(p.channel, &text, &fds);
        for (int f : fds) {
            if (f >= 0) close(f);
        }
        if (r == -1) return;
        if (r <= 0) {
            ctx.log("parked launch " + std::to_string(p.n) + "'s stage closed its channel");
            ctx.unwatchFd(p.channel);
            closeFd(&p.channel);
            return;   // its exit (stageExited) reaps it
        }
        const ChanIn m = parseChannel(text);
        if (m.kind == ChanKind::Spawn) {
            sendPacket(p.channel, "spawn-failed one game per launch");
        } else if (m.kind == ChanKind::Signal) {
            signalGame(ctx, p, m.signal);   // its ladder, when it is closed
        } else if (m.kind != ChanKind::Hello) {
            ctx.log("parked launch " + std::to_string(p.n) + "'s stage: " + text);
        }
    }
}

void LaunchModule::closeParked(Context& ctx, size_t i, bool now, const std::string& why) {
    Active& p = parked_[i];
    p.closing = true;
    const char* verb = now ? kCloseNowVerb : kCloseVerb;
    if (p.channel >= 0 && sendPacket(p.channel, verb)) {
        ctx.log("parked launch " + std::to_string(p.n) + " closes (" + verb + "): " + why);
        publishParked(ctx);
        return;
    }
    killParked(ctx, i, why + " (its stage cannot be asked)");
}

// Kills a parked launch at once: cgroup.kill, which a frozen cgroup obeys. Nano is not started again
// (it runs); the launch is reaped as its processes go.
void LaunchModule::killParked(Context& ctx, size_t i, const std::string& why) {
    Active& p = parked_[i];
    p.closing = true;
    ctx.kmsg("parked launch " + std::to_string(p.n) + " (" + p.spec.definition + ") is ended: " + why);
    killLaunchOf(ctx, p);
    publishParked(ctx);
    ctx.setTimerIn(kTimerParkedReap, kReapPollMs);
}

void LaunchModule::checkParked(Context& ctx) {
    bool waiting = false;
    for (size_t i = parked_.size(); i-- > 0;) {
        Active& p = parked_[i];
        if (p.stagePid != 0 || p.gamePid != 0) continue;
        CgroupEvents ev;
        if (p.hasCgroup && tree_.events(tree_.launchDir(p.n), &ev) && ev.populated) {
            waiting = true;   // helpers left in the cgroup: killed again, polled
            killLaunchOf(ctx, p);
            continue;
        }
        finishParked(ctx, i);
    }
    if (waiting) ctx.setTimerIn(kTimerParkedReap, kReapPollMs);
}

void LaunchModule::finishParked(Context& ctx, size_t i) {
    Active p = parked_[i];
    parked_.erase(parked_.begin() + static_cast<std::ptrdiff_t>(i));
    if (p.channel >= 0) {
        ctx.unwatchFd(p.channel);
        closeFd(&p.channel);
    }
    if (p.hasCgroup) {
        dropCgroup(ctx, p);
    }
    dropPrograms(ctx, &p);
    updatePorts(ctx);
    ctx.kmsg("parked launch " + std::to_string(p.n) + " ended");
    publishParked(ctx);
    if (parked_.empty()) unwatchPressure(ctx);
    // A replace waited for it: the new launch starts now (Nano has gone), or once Nano has.
    if (a_.replaceN == p.n) {
        a_.replaceN = 0;
        ctx.cancelTimer(kTimerReplace);
        if (phase_ == Phase::WaitingForReplace) startLaunch(ctx);
    }
}

void LaunchModule::publishParked(Context& ctx) {
    const std::vector<ParkedEntry> entries = parkedEntries();
    std::string err;
    AtomicWriteOptions opts;
    opts.durable = false;   // the run directory is tmpfs
    if (!writeFileAtomic(ctx.path(kParkedJson), parkedJson(entries), opts, &err)) {
        ctx.log("parked.json not written: " + err);
    }
    // The key last: who watches it reads the file then.
    ConfigStore& s = ctx.store();
    const std::string key = parkedKey(entries);
    if (s.get(kKeyParked) != key) s.set(kKeyParked, key);
}

// Section 6: memory pressure ends the oldest parked launch, as Android's lmkd ends cached apps. A PSI
// trigger on /proc/pressure/memory (AOSP lmkd's partial-stall default), else MemAvailable read once
// a second; only while a launch is parked, so an image with none parked wakes for nothing.
void LaunchModule::watchPressure(Context& ctx) {
    if (parked_.empty() || psiFd_ >= 0 || ctx.timerSet(kTimerMemPoll)) return;
    const int fd = open(ctx.path(kPressureMemory).c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0) {
        const size_t len = strlen(kPsiTrigger) + 1;   // the trigger is written with its NUL
        // Priority events only: the kernel's poll of a trigger always says readable (psi_trigger_poll),
        // which would end each parked app as soon as it is parked.
        if (write(fd, kPsiTrigger, len) == static_cast<ssize_t>(len) && ctx.watchFd(fd, kFdPressure, true)) {
            psiFd_ = fd;
            ctx.log("memory pressure is watched (PSI: " + std::string(kPsiTrigger) + ")");
            return;
        }
        close(fd);
    }
    ctx.log("no PSI trigger (" + std::string(strerror(errno)) + "): MemAvailable is read once a second");
    ctx.setTimerIn(kTimerMemPoll, kMemPollMs);
}

void LaunchModule::unwatchPressure(Context& ctx) {
    if (psiFd_ >= 0) {
        ctx.unwatchFd(psiFd_);
        closeFd(&psiFd_);
    }
    ctx.cancelTimer(kTimerMemPoll);
}

void LaunchModule::onPressure(Context& ctx, const std::string& why) {
    if (ctx.now() - lastEvict_ < kEvictGapMs) return;   // one a second at most
    for (size_t i = 0; i < parked_.size(); ++i) {
        if (parked_[i].closing) continue;
        lastEvict_ = ctx.now();
        killParked(ctx, i, why + ": the oldest parked launch is evicted");
        return;
    }
}

void LaunchModule::onTimer(Context& ctx, int id) {
    switch (id) {
        case kTimerNanoExit:
            if (phase_ != Phase::WaitingForNano) return;
            // A worker of its menu may wait for a share that has stopped answering. Its exit starts the launch.
            if (ctx.killNano()) {
                ctx.log("Nano did not exit in time after its launch request: it is killed, and the launch starts");
            } else {
                ctx.setTimerIn(kTimerNanoExit, kNanoCoreLookMs);
            }
            return;
        case kTimerReplace: {
            // The parked launch's ladder took too long: what is left of it is killed, and the new
            // launch goes on (the killed one is reaped as its processes go).
            const int i = a_.replaceN > 0 ? parkedIndex(a_.replaceN) : -1;
            if (i >= 0) {
                const Ms limit = closeLimitMs(parked_[static_cast<size_t>(i)].spec.closeGraceMs);
                killParked(ctx, static_cast<size_t>(i),
                           "its ladder did not end within " + std::to_string(limit / 1000) + " s for a replace");
            }
            a_.replaceN = 0;
            if (phase_ == Phase::WaitingForReplace) {
                phase_ = Phase::WaitingForNano;
                startLaunch(ctx);
            }
            return;
        }
        case kTimerParkedReap: checkParked(ctx); return;
        case kTimerThen:
            // Neither the park nor the close came: the game runs on, and its end is an end again.
            if (then_.on) ctx.log("the running launch was not parked: the launch waiting for it is dropped");
            if (then_.on) writeSpecBack(ctx);
            then_ = Then();
            return;
        case kTimerMemPoll: {
            if (parked_.empty()) return;
            std::string meminfo;
            const long avail = readFile(ctx.path(kMeminfo), &meminfo) ? android::lowmem::memAvailableKb(meminfo) : -1;
            if (avail >= 0 && avail < kEvictAvailableKb) {
                onPressure(ctx, "MemAvailable " + std::to_string(avail) + " kB");
            }
            ctx.setTimerIn(kTimerMemPoll, kMemPollMs);
            return;
        }
        case kTimerSpawnWait:
            if (phase_ != Phase::Starting) return;
            ctx.kmsg("thimsy-stage asked for no game in time: ending launch " + std::to_string(a_.n));
            endLaunch(ctx, "the stage started no game");
            return;
        case kTimerStage:
            // The stage hangs: only its exit would have ended the launch and brought Nano back.
            if (phase_ == Phase::Between || phase_ == Phase::StartingNext) a_.switchFailed = true;
            ctx.kmsg("thimsy-stage did not end launch " + std::to_string(a_.n) + " in time: the session does");
            endLaunch(ctx, "the stage hangs");
            return;
        case kTimerReap: checkEnded(ctx); return;
        case kTimerPicture:
            if (ctx.store().get(kKeyLeftPicture) != "1") return;   // Nano has it
            // No Nano came, and a dark screen is better than a launcher that answers nothing. The kernel's
            // console comes as the card's last file closes: this one, unless a parked game has its own.
            ctx.store().set(kKeyLeftPicture, "");
            if (phase_ != Phase::Idle) return;
            ctx.kmsg("Nano did not come for the launcher's last picture: it is taken off the screen");
            screensOff(ctx);
            closeFd(&held_);
            return;
        default: return;
    }
}

}  // namespace

std::unique_ptr<Module> makeLaunchModuleWith(LaunchIo io) {
    return std::unique_ptr<Module>(new LaunchModule(std::move(io)));
}

std::unique_ptr<Module> makeLaunchModule() {
    LaunchIo io;
    io.open = [](const std::string& path) { return ::open(path.c_str(), O_RDWR | O_CLOEXEC); };
    io.ioctl = kms::sysIoctl;
    return makeLaunchModuleWith(std::move(io));
}

}  // namespace session
}  // namespace thimsy
