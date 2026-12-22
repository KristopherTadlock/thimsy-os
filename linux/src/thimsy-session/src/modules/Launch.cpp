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
#include <sstream>

#include "core/NanoJail.h"
#include "core/Requests.h"
#include "core/SleepPlan.h"
#include "modules/Battery.h"
#include "io/Cgroup.h"
#include "io/Privileges.h"
#include "io/Proc.h"
#include "thimsy/atomic_file.h"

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
    if (!json::parse(text, &v, &perr)) return fail(err, "not JSON: " + perr);
    if (!v.isObject()) return fail(err, "not a JSON object");
    Spec s;
    if (const json::Value* ver = v.find("version")) {
        if (!ver->isInt() || ver->asInt() != 1) return fail(err, "version must be 1");
    }
    for (const json::Member& m : v.members()) {
        if (m.value.isString()) s.extra[m.key] = m.value.asString();
    }
    s.definition = v["definition"].asString("");
    if (!validDefinitionId(s.definition)) return fail(err, "no valid \"definition\"");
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

std::vector<std::string> definitionDirs(bool safeMode) {
    if (safeMode) return {kShippedDefinitions};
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
    return true;
}

GameInfo gameInfoOf(const Spec& spec) {
    GameInfo g;
    g.definition = spec.definition;
    g.kind = spec.kind;
    g.abi = spec.abi;
    g.hook = spec.hook == "none" ? "off" : "on";
    g.display = spec.display;
    for (const auto& kv : spec.extra) {
        if (!oneOf(kv.first, {"definition", "kind", "abi", "display", "browser"})) g.extra[kv.first] = kv.second;
    }
    // The defaults the spec filled in, as fields (the raw hook mode and sdl choice).
    g.extra["hook"] = spec.hook;
    g.extra["sdl"] = spec.sdl;
    // The launch's rotation, for ShaderPreload's THIMSY_PANEL_ROTATION (CU-SHADER-PKG-4).
    g.extra["rotation"] = std::to_string(spec.rotation);
    if (spec.browser) g.extra["browser"] = "1";
    return g;
}

std::vector<std::string> groupNamesFor(const std::string& kind, bool isGame) {
    return nanoGroupNames(isGame && kind == "port");   // core/Accounts.h: Nano's own, plus uinput
}

void overlayEnvironment(const GameInfo& game, bool withStage, const std::function<bool(const std::string&)>& exists,
                        Env* env) {
    if (game.display == "wayland") return;   // O7's Stage sets its own
    env->set("SDL_VIDEODRIVER", "kmsdrm");
    env->set("SDL_JOYSTICK_HIDAPI", "0");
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
    // ORIENT D4d (CU-W40-D4-4): a definition whose rotation mode is "hook" is turned by the plane
    // hook's copy (libthimsy-plane core/turn.h), for a port whose own SDL cannot be replaced. Only
    // with the hook in the game; the hook turns only on a portrait panel.
    if (field("rotation_mode") == kRotationModeHook && field("hook") != "none") env->set(kTurnCopyVar, "1");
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
    for (const auto& kv : spec.env) e.set(kv.first, kv.second);
    for (const std::string& entry : session.entries()) {
        const size_t eq = entry.find('=');
        if (eq == std::string::npos) continue;
        const std::string name = entry.substr(0, eq);
        const std::string value = entry.substr(eq + 1);
        if (name == "LD_PRELOAD") {
            e.prepend(name, value);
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
    if (w.size() == 2 && w[0] == "closed" &&
        (w[1] == "graceful" || w[1] == "term" || w[1] == "killed")) {
        m.kind = ChanKind::Closed;
        m.why = w[1];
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

}  // namespace launch

namespace {

using namespace launch;

enum TimerId { kTimerNanoExit = 1, kTimerSpawnWait, kTimerReap };
enum FdId { kFdChannel = 1 };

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
    bool asNano = false;
    uid_t uid = 0;
    gid_t gid = 0;
    std::vector<gid_t> groups;
    // RLIMIT_NICE and RLIMIT_MEMLOCK set while still root, for asNano (rtprio above is the
    // launch's own): the stage's, whose overlay and rescue screen lock their memory and raise
    // their priority as they did as root. Left as inherited (negative) for the game.
    UserLimits limits;
};

std::function<bool(std::string*)> childSetup(ChildSetup cs) {
    return [cs](std::string* err) -> bool {
        // Nano's eMMC jail (decision I40), as when Nano forked the game: fail closed, as for Nano.
        if ((!cs.jailMask.empty() || !cs.jailDirs.empty()) && !applyJail(cs.jailMask, cs.jailDirs, err)) {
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
        if (cs.asNano) {
            UserCreds creds;
            creds.uid = cs.uid;
            creds.gid = cs.gid;
            creds.groups = cs.groups;
            creds.limits = cs.limits;
            if (!dropToUser(creds, err)) {
                *err = "dropping to nano: " + *err;
                return false;
            }
        }
        return true;
    };
}

// Nano's user and the named groups (core/Accounts.h nanoCreds); a group /etc/group lacks is logged
// and left out. The limits are the launch's own (cs.rtprio), not Nano's.
void setNanoCreds(Context& ctx, const std::vector<std::string>& names, ChildSetup* cs) {
    std::vector<std::string> missing;
    const UserCreds c = nanoCreds(readAccounts(ctx.path("")), names, UserLimits{}, &missing);
    for (const std::string& g : missing) ctx.log("no group " + g + " in /etc/group: the launch runs without it");
    cs->uid = c.uid;
    cs->gid = c.gid;
    cs->groups = c.groups;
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

std::string howEnded(int st) {
    if (WIFSIGNALED(st)) return "signal " + std::to_string(WTERMSIG(st));
    return "exit " + std::to_string(WIFEXITED(st) ? WEXITSTATUS(st) : 0);
}

class LaunchModule : public Module {
 public:
    const char* name() const override { return "Launch"; }

    void declare(Declarations& d) override {
        d.verb("launch");
        d.verb("next");
        d.sleepStep(SleepPhase::PreSuspend, kFreezeRank, "freeze");
        d.sleepStep(SleepPhase::PostWake, kThawRank, "thaw");
    }

    bool start(Context& ctx) override;
    void stop(Context& ctx) override;
    std::string onRequest(Context& ctx, const Request& r) override;
    void onTimer(Context& ctx, int id) override;
    void onFdReady(Context& ctx, int fd, int id) override;
    void onLaunchReady(Context& ctx) override;
    Ms closeGame(Context& ctx, bool now) override;
    void gameEnvironment(Context& ctx, const GameInfo& game, Env& env) override;
    void onSleepStep(Context& ctx, SleepPhase phase, const std::string& id) override;

 private:
    enum class Phase { Idle, WaitingForNano, Starting, Running, Between, StartingNext, Ending };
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
        int channel = -1;
        Ms endingSince = 0;
        bool warnedSlow = false;
        std::string closedHow;   // the stage's `closed <how>` for this launch (parity-07), "" if none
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
    };

    bool stageInstalled(Context& ctx) const;
    bool lookUpDefinition(Context& ctx, const std::string& definition, bool safeMode, std::string* kind, bool* browser, std::string* err) const;
    void answer(Context& ctx, const std::string& result);
    void answerNext(Context& ctx, const std::string& result);
    std::string onNextRequest(Context& ctx, const Request& r);
    void refuseNext(Context& ctx, const std::string& why);
    // The launch could not start: answered, Nano comes back.
    void failStart(Context& ctx, const std::string& why);
    bool startStage(Context& ctx, std::string* err);
    // Forks the game with the stdio given (-1: the default). Returns its pid, or -1 with *err.
    pid_t spawnGame(Context& ctx, int inFd, int outFd, int errFd, std::string* err);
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
    void endLaunch(Context& ctx, const std::string& why);
    void checkEnded(Context& ctx);
    void finishLaunch(Context& ctx);
    void clearKeys(Context& ctx);
    void recordQuickResume(Context& ctx);
    void cleanLeftovers(Context& ctx);

    CgroupTree tree_{"", true};
    bool cgroupOk_ = false;
    int nextN_ = 1;
    Phase phase_ = Phase::Idle;
    Active a_;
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
    return true;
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
            }
        }
    }
    // Keys an earlier session left: no stage runs now.
    ConfigStore& s = ctx.store();
    if (!s.get(kKeyStagePid).empty()) s.set(kKeyStagePid, "");
    if (!s.get(kKeyGameDefinition).empty()) s.set(kKeyGameDefinition, "");
    if (!s.get(kKeyGameBrowser).empty()) s.set(kKeyGameBrowser, "");
    int64_t pid = 0;
    const std::string game = s.get(kKeyGamePid);
    if (!game.empty() && (!parseInt64(game, &pid) || pid <= 1 || !alive(static_cast<pid_t>(pid)))) {
        s.set(kKeyGamePid, "");
    }
}

void LaunchModule::stop(Context& ctx) {
    switch (phase_) {
        case Phase::Idle: return;
        case Phase::WaitingForNano:
            ctx.cancelLaunch();
            answer(ctx, "error:the session is stopping");
            phase_ = Phase::Idle;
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
        std::string err;
        if (!tree_.removeLaunch(a_.n, &err)) ctx.log("launch-" + std::to_string(a_.n) + " stays: " + err);
    }
    clearKeys(ctx);
    phase_ = Phase::Idle;
    a_ = Active();
}

bool LaunchModule::stageInstalled(Context& ctx) const {
    return ctx.sysfs().exists(kStageMarker) && access(ctx.tool(kStageBin).c_str(), X_OK) == 0;
}

bool LaunchModule::lookUpDefinition(Context& ctx, const std::string& definition, bool safeMode,
                                    std::string* kind, bool* browser, std::string* err) const {
    for (const std::string& dir : definitionDirs(safeMode)) {
        const std::string path = dir + "/" + definition + ".json";
        std::string text;
        if (!readFile(ctx.path(path), &text)) continue;
        json::Value def;
        std::string perr;
        if (!json::parse(text, &def, &perr) || !def.isObject()) return fail(err, path + " is not a JSON object");
        *kind = definitionKind(def);
        *browser = definitionBrowser(def);
        return true;
    }
    return fail(err, "no definition " + definition + (safeMode ? " (safe mode: shipped ones only)" : ""));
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
    if (a_.channel >= 0) sendPacket(a_.channel, kCloseVerb);
}

std::string LaunchModule::onNextRequest(Context& ctx, const Request& r) {
    if (!r.arg.empty()) return "error:next takes no argument";
    if (phase_ != Phase::Between || a_.nextPending) {
        // Not between: refuse, and (design) send close only when a launch is between/running?
        // Before between the old game may still run; a stray next must not kill it. The design's
        // "otherwise ... sends close" is for a next in Between that fails its checks.
        return "error:not between games";
    }
    std::string text;
    if (!readFile(ctx.path(kLaunchJson), &text)) {
        a_.nextRequest = r; a_.nextAnswered = false; a_.nextPending = true;
        refuseNext(ctx, std::string("no ") + kLaunchJson);
        return "";
    }
    Spec spec;
    std::string err;
    if (!parseSpec(text, &spec, &err)) {
        a_.nextRequest = r; a_.nextAnswered = false; a_.nextPending = true;
        refuseNext(ctx, "launch.json: " + err);
        return "";
    }
    const bool safeMode = ctx.store().get(kKeySafeMode) == "1";
    std::string defKind;
    if (!lookUpDefinition(ctx, spec.definition, safeMode, &defKind, &err) ||
        !checkAgainstDefinition(&spec, defKind, safeMode, &err)) {
        a_.nextRequest = r; a_.nextAnswered = false; a_.nextPending = true;
        refuseNext(ctx, err);
        return "";
    }
    a_.nextSpec = spec;
    a_.nextRequest = r;
    a_.nextAnswered = false;
    a_.nextPending = true;
    phase_ = Phase::StartingNext;
    ctx.store().set(kKeyGameDefinition, spec.definition);
    if (a_.channel < 0 || !sendPacket(a_.channel, "next")) {
        refuseNext(ctx, "the stage channel is closed");
        return "";
    }
    ctx.log("next game " + spec.definition + " (" + spec.kind + ") asked of the stage");
    return "";
}

std::string LaunchModule::onRequest(Context& ctx, const Request& r) {
    if (r.name == "next") return onNextRequest(ctx, r);
    if (!r.arg.empty()) return "error:launch takes no argument";
    if (phase_ != Phase::Idle) return "error:a launch is already starting or running";
    std::string text;
    if (!readFile(ctx.path(kLaunchJson), &text)) return std::string("error:no ") + kLaunchJson;
    Active next;
    std::string err;
    if (!parseSpec(text, &next.spec, &err)) return "error:launch.json: " + err;
    next.request = r;
    a_ = next;
    const bool safeMode = ctx.store().get(kKeySafeMode) == "1";
    std::string defKind;
    bool defBrowser = false;
    if (!lookUpDefinition(ctx, a_.spec.definition, safeMode, &defKind, &defBrowser, &err) ||
        !checkAgainstDefinition(&a_.spec, defKind, defBrowser, safeMode, &err)) {
        a_ = Active();
        ctx.log("launch refused: " + err);
        return "error:" + err;
    }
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

void LaunchModule::failStart(Context& ctx, const std::string& why) {
    ctx.kmsg("launch of " + a_.spec.definition + " failed: " + why);
    answer(ctx, "error:" + why);
    closeChannel(ctx);
    if (a_.hasCgroup) {
        std::string err;
        tree_.kill(tree_.launchDir(a_.n), &err);
        if (!tree_.removeLaunch(a_.n, &err)) ctx.log("launch-" + std::to_string(a_.n) + " stays: " + err);
    }
    clearKeys(ctx);
    phase_ = Phase::Idle;
    a_ = Active();
    ctx.launchEnded();   // Nano comes back
}

void LaunchModule::onLaunchReady(Context& ctx) {
    if (phase_ != Phase::WaitingForNano) {
        ctx.launchEnded();   // nothing to start: Nano must not stay held
        return;
    }
    ctx.cancelTimer(kTimerNanoExit);
    phase_ = Phase::Starting;
    a_.n = nextN_++;
    std::string err;
    if (cgroupOk_) {
        if (!tree_.makeLaunch(a_.n, kRunAsNano, kNanoUid, kNanoGid, &err)) {
            failStart(ctx, "cgroup: " + err);
            return;
        }
        a_.hasCgroup = true;
    }
    ctx.store().set(kKeyGameDefinition, a_.spec.definition);
    ctx.store().set(kKeyGameBrowser, a_.spec.browser ? "1" : "");
    a_.withStage = stageInstalled(ctx);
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
    if (a_.withStage) {
        if (!startStage(ctx, &err)) {
            failStart(ctx, err);
            return;
        }
        ctx.setTimerIn(kTimerSpawnWait, kSpawnWaitMs);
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
    cs.asNano = kRunAsNano && !ctx.fakeHw();
    if (cs.asNano) setNanoCreds(ctx, groupNamesFor(a_.spec.kind, false), &cs);
    cs.limits = stageLimits();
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
    cs.asNano = kRunAsNano && !ctx.fakeHw();
    if (cs.asNano) setNanoCreds(ctx, groupNamesFor(a_.spec.kind, true), &cs);
    s.preExec = childSetup(cs);
    Context* c = &ctx;
    const pid_t pid = ctx.spawn(s, [this, c](pid_t p, int st) { gameExited(*c, p, st); });
    if (pid <= 0) {
        fail(err, "cannot start " + a_.spec.argv[0]);
        return -1;
    }
    a_.gamePid = pid;
    a_.gameSpawned = true;
    ctx.store().set(kKeyGamePid, std::to_string(pid));
    ctx.kmsg("launch " + std::to_string(a_.n) + ": game " + std::to_string(pid) + " (" + a_.spec.argv[0] + ")" +
             (a_.spec.kind == "port" && cs.asNano ? " with uinput" : ""));
    return pid;
}

void LaunchModule::gameEnvironment(Context& ctx, const GameInfo& game, Env& env) {
    const bool withStage = phase_ != Phase::Idle && a_.withStage;
    const Sysfs& fs = ctx.sysfs();
    overlayEnvironment(game, withStage, [&fs](const std::string& p) { return fs.exists(p); }, &env);
}

void LaunchModule::onFdReady(Context& ctx, int fd, int id) {
    if (id != kFdChannel || fd != a_.channel) return;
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
                ctx.log("the stage is between games (a switch)");
            }
            return;
        case ChanKind::NextFailed:
            ctx.log("the stage refused next: " + m.why);
            if (phase_ == Phase::StartingNext) phase_ = Phase::Between;
            refuseNext(ctx, m.why.empty() ? "next failed" : m.why);
            return;
        case ChanKind::Closed:
            a_.closedHow = m.why;
            ctx.log("the stage closed the game: " + m.why);
            return;
        case ChanKind::Frozen:
        case ChanKind::FreezeFailed:
        case ChanKind::Thawed:
        case ChanKind::ThawFailed:
            ctx.log("a late answer from the stage: " + text);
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
        ctx.store().set(kKeyGameDefinition, a_.spec.definition);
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
    if (phase_ == Phase::Between || phase_ == Phase::StartingNext) {
        // Design: a sleep while Between waits until spawned or the launch's end (at most the
        // stage's 20 s between timer). Poll the channel, handling packets, until Running/Ending/Idle
        // or 20 s; then freeze/thaw as usual for the new game (or nothing, if it ended).
        const Ms until = realNow() + 20000;
        while ((phase_ == Phase::Between || phase_ == Phase::StartingNext) && a_.channel >= 0 &&
               realNow() < until) {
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
        if (phase_ != Phase::Running && phase_ != Phase::Starting) return;
    }
    if (phase_ != Phase::Starting && phase_ != Phase::Running) return;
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
    if (pid != a_.stagePid) return;
    a_.stagePid = 0;
    if (ctx.store().get(kKeyStagePid) == std::to_string(pid)) ctx.store().set(kKeyStagePid, "");
    ctx.log("thimsy-stage " + std::to_string(pid) + " ended (" + howEnded(st) + ")");
    // What the stage sent before it exited and is still queued (its `closed <how>`, parity-07): the
    // channel's readiness and the stage's SIGCHLD come from one epoll_wait in no set order.
    drainChannel(ctx);
    if (WIFEXITED(st) && WEXITSTATUS(st) == 4) a_.switchFailed = true;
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
    if (pid != a_.gamePid) return;
    a_.gamePid = 0;
    if (ctx.store().get(kKeyGamePid) == std::to_string(pid)) ctx.store().set(kKeyGamePid, "");
    ctx.log("the game " + std::to_string(pid) + " ended (" + howEnded(st) + ")");
    if (a_.channel >= 0) sendPacket(a_.channel, exitedMessage(pid, st));
    if (phase_ == Phase::Ending) {
        checkEnded(ctx);
    } else if (!a_.withStage) {
        endLaunch(ctx, "the game ended");
    }
    // With a stage, the stage ends the launch: it kills the game's cgroup and exits.
}

// The session closes the game (a power-off or reboot): the stage's close ladder (STAGE-2, W40-D1).
// Only a launch the stage runs and whose channel is open; otherwise the session signals the game.
Ms LaunchModule::closeGame(Context& ctx, bool now) {
    if (phase_ != Phase::Starting && phase_ != Phase::Running && phase_ != Phase::Between &&
        phase_ != Phase::StartingNext)
        return 0;
    if (!a_.withStage || a_.stagePid <= 0 || a_.channel < 0) return 0;
    const char* verb = now ? kCloseNowVerb : kCloseVerb;
    if (!sendPacket(a_.channel, verb)) {
        ctx.log(std::string("the launch channel took no \"") + verb + "\": the session closes the game itself");
        return 0;
    }
    ctx.log(std::string("asked the stage to ") + verb + " launch " + std::to_string(a_.n));
    return now ? kStageCloseNowWaitMs : kStageCloseWaitMs;
}

void LaunchModule::killLaunch(Context& ctx) {
    std::string err;
    if (a_.hasCgroup && tree_.kill(tree_.launchDir(a_.n), &err)) {
        ctx.log("cgroup.kill on launch-" + std::to_string(a_.n));
        if (!ctx.fakeHw()) return;   // the fake tree kills nothing: the groups below do
    } else if (a_.hasCgroup) {
        // Before 5.14 there is no cgroup.kill: each process the cgroups list.
        ctx.log("cgroup.kill: " + err + "; killing the launch's processes one by one");
        for (const std::string& d : {tree_.gameDir(a_.n), tree_.stageDir(a_.n), tree_.launchDir(a_.n)}) {
            for (pid_t p : tree_.procs(d)) ::kill(p, SIGKILL);
        }
    }
    // The groups too (each was started in its own session); a no-op when they are gone.
    if (a_.gamePid > 1) ::kill(-a_.gamePid, SIGKILL);
    if (a_.stagePid > 1) ::kill(-a_.stagePid, SIGKILL);
}

void LaunchModule::endLaunch(Context& ctx, const std::string& why) {
    if (phase_ == Phase::Idle || phase_ == Phase::Ending || phase_ == Phase::WaitingForNano) return;
    ctx.log("launch " + std::to_string(a_.n) + " ends: " + why);
    phase_ = Phase::Ending;
    ctx.cancelTimer(kTimerSpawnWait);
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
        empty = tree_.events(tree_.launchDir(a_.n), &ev) && !ev.populated;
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
    if (a_.hasCgroup) {
        std::string err;
        if (!tree_.removeLaunch(a_.n, &err)) ctx.log("launch-" + std::to_string(a_.n) + " stays: " + err);
    }
    clearKeys(ctx);
    recordQuickResume(ctx);
    ctx.kmsg("launch " + std::to_string(a_.n) + " ended");
    const bool notice = a_.switchFailed;
    phase_ = Phase::Idle;
    a_ = Active();
    if (notice) writeNanoNotice(ctx, "launch_failed", "");
    ctx.launchEnded();   // Nano comes back
}

// Quick Resume (parity-07): Android's RootWindowContainer rule. A normal exit disarms the prime; a
// shutdown close that did not save disarms it too, so no older state is resumed. A shutdown close
// saved only when the game ended in the ladder's graceful step (the stage's `closed graceful`) and
// Nano's Launcher gave this launch RetroArch's auto save (kKeyLaunchAutosave "1"): then the prime
// stays armed and the record says its state was saved. Before launchEnded(), so the home that
// starts next never sees a stale prime.
void LaunchModule::recordQuickResume(Context& ctx) {
    ConfigStore& s = ctx.store();
    const bool saved = a_.closedHow == "graceful" && s.get(kKeyLaunchAutosave) == "1";
    if (s.get(kKeyShutdownStarted) == "1" && saved) {
        s.set(kKeyQrClosed, "graceful");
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
    if (!s.get(kKeyGameBrowser).empty()) s.set(kKeyGameBrowser, "");
}

void LaunchModule::onTimer(Context& ctx, int id) {
    switch (id) {
        case kTimerNanoExit:
            if (phase_ != Phase::WaitingForNano) return;
            ctx.cancelLaunch();
            ctx.log("Nano did not exit within 5 s of its launch request: the launch is dropped");
            answer(ctx, "error:Nano did not exit");
            phase_ = Phase::Idle;
            a_ = Active();
            return;
        case kTimerSpawnWait:
            if (phase_ != Phase::Starting) return;
            ctx.kmsg("thimsy-stage asked for no game within 15 s: ending launch " + std::to_string(a_.n));
            endLaunch(ctx, "the stage started no game");
            return;
        case kTimerReap: checkEnded(ctx); return;
        default: return;
    }
}

}  // namespace

std::unique_ptr<Module> makeLaunchModule() { return std::unique_ptr<Module>(new LaunchModule()); }

}  // namespace session
}  // namespace thimsy
