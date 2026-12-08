// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/ShareIo.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "core/Module.h"
#include "io/Proc.h"
#include "io/Sysfs.h"

namespace thimsy {
namespace session {
namespace shares {

namespace {

constexpr const char kMountInfo[] = "/proc/self/mountinfo";
constexpr const char kLogFile[] = "/run/thimsy/log/shares.log";
// The fake hardware's mount and umount programs are short scripts.
constexpr int kFakeToolTimeoutMs = 10000;

// One line to the attempt's log (its stdout, the log file). write(2): the child ends with _exit,
// which would drop anything left in stdio's buffer.
void childSay(const std::string& s) {
    const std::string line = "share-mount: " + s + "\n";
    ssize_t n = write(1, line.data(), line.size());
    (void)n;
}

bool readFile(const std::string& path, std::string* out) {
    out->clear();
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[4096];
    for (;;) {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        out->append(buf, static_cast<size_t>(n));
    }
    close(fd);
    return true;
}

// mkdir -p.
bool makeDirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++) {
        if (i < path.size() && path[i] != '/') continue;
        const std::string part = path.substr(0, i);
        if (mkdir(part.c_str(), 0755) != 0 && errno != EEXIST) return false;
    }
    return true;
}

// The server's numeric address: a literal as it is; else getaddrinfo's first IPv4 answer, or its
// first answer. *gaiError: getaddrinfo's code when it failed.
bool resolveHost(const std::string& host, std::string* address, int* gaiError) {
    unsigned char probe[sizeof(struct in6_addr)];
    if (inet_pton(AF_INET, host.c_str(), probe) == 1 || inet_pton(AF_INET6, host.c_str(), probe) == 1) {
        *address = host;
        return true;
    }
    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_ADDRCONFIG;
    struct addrinfo* res = nullptr;
    const int g = getaddrinfo(host.c_str(), nullptr, &hints, &res);
    if (g != 0 || res == nullptr) {
        *gaiError = g != 0 ? g : EAI_NONAME;
        if (res != nullptr) freeaddrinfo(res);
        return false;
    }
    const struct addrinfo* pick = res;
    for (const struct addrinfo* a = res; a != nullptr; a = a->ai_next) {
        if (a->ai_family == AF_INET) {
            pick = a;
            break;
        }
    }
    char text[INET6_ADDRSTRLEN] = {};
    const void* src = nullptr;
    if (pick->ai_family == AF_INET) {
        src = &reinterpret_cast<const struct sockaddr_in*>(pick->ai_addr)->sin_addr;
    } else if (pick->ai_family == AF_INET6) {
        src = &reinterpret_cast<const struct sockaddr_in6*>(pick->ai_addr)->sin6_addr;
    }
    const bool ok = src != nullptr && inet_ntop(pick->ai_family, src, text, sizeof text) != nullptr;
    freeaddrinfo(res);
    if (!ok) {
        *gaiError = EAI_FAIL;
        return false;
    }
    *address = text;
    return true;
}

// What one attempt needs, copied into the child before fork.
struct Attempt {
    Config config;
    std::string mountPoint;      // /mnt/shares/<name>, as the mount table names it
    std::string target;          // where to mount: the root + mountPoint
    std::string mountInfoPath;   // the root + /proc/self/mountinfo
    bool fake = false;
    std::string mountTool;       // fake hardware: the tool directory's mount
    std::string root;            // fake hardware: THIMSY_ROOT for it
};

// Fake hardware: the tool directory's mount, given the call with the password redacted. Its exit
// status stands for the errno (0 mounted).
int fakeMount(const Attempt& a, const MountCall& m) {
    SpawnSpec s;
    std::string opts = redactData(m.data);
    if ((m.flags & MS_RDONLY) != 0) opts += ",ro";
    s.argv = {a.mountTool, "-t", m.fsType, "-o", opts, m.source, a.target};
    if (!a.root.empty()) s.env.push_back("THIMSY_ROOT=" + a.root);
    s.newSession = false;
    const int st = runWait(s, kFakeToolTimeoutMs);
    if (st == 0) return 0;
    if (st > 0 && st < 126) return st;
    return EIO;
}

// The child's work (ShareIo.h): never returns.
[[noreturn]] void runAttempt(const Attempt& a) {
    const Config& c = a.config;
    std::string info;
    // A mount the session lost track of (an attempt it gave up on that went through after all):
    // kept, never stacked.
    if (readFile(a.mountInfoPath, &info) && mountInfoHas(info, a.mountPoint)) {
        childSay(a.mountPoint + " is mounted already");
        _exit(exitCodeFor(true, Error::None));
    }
    if (mkdir(a.target.c_str(), 0755) != 0 && errno != EEXIST) {
        childSay("cannot make " + a.mountPoint + ": " + strerror(errno));
        _exit(exitCodeFor(false, Error::Failed));
    }
    std::string address;
    int gai = 0;
    if (!resolveHost(c.host, &address, &gai)) {
        childSay("share " + std::to_string(c.slot) + ": cannot find " + c.host + ": " + gai_strerror(gai));
        rmdir(a.target.c_str());
        _exit(exitCodeFor(false, classifyResolveError(gai)));
    }
    const std::vector<MountCall> calls = mountCalls(c, address);
    if (calls.empty()) {
        childSay("share " + std::to_string(c.slot) + ": " + configProblem(c));
        rmdir(a.target.c_str());
        _exit(exitCodeFor(false, Error::Failed));
    }
    Error worst = Error::None;
    for (const MountCall& m : calls) {
        int err = 0;
        if (a.fake) {
            err = fakeMount(a, m);
        } else if (::mount(m.source.c_str(), a.target.c_str(), m.fsType.c_str(), m.flags, m.data.c_str()) != 0) {
            err = errno;
        }
        if (err == 0) {
            childSay("share " + std::to_string(c.slot) + ": " + m.what + " " + m.source + " mounted at " +
                     a.mountPoint);
            _exit(exitCodeFor(true, Error::None));
        }
        const Error e = classifyMountErrno(c.kind, err);
        childSay("share " + std::to_string(c.slot) + ": " + m.what + " " + m.source + " (" + address +
                 "): " + strerror(err) + " (" + errorKey(e) + ")");
        worst = worst == Error::None ? e : moreTelling(worst, e);
        if (!tryNextCall(c.kind, e)) break;
    }
    rmdir(a.target.c_str());
    _exit(exitCodeFor(false, worst));
}

class SystemShareIo : public ShareIo {
 public:
    explicit SystemShareIo(Context& ctx) : ctx_(ctx), fake_(ctx.fakeHw()) {}

    bool prepareRoot(std::string* err) override {
        if (fake_) {
            if (makeDirs(ctx_.path(kSharesRoot))) return true;
            *err = std::string("cannot make ") + ctx_.path(kSharesRoot) + ": " + strerror(errno);
            return false;
        }
        if (mountInfoHas(mountInfo(), kSharesRoot)) return true;
        const std::string root = ctx_.path(kSharesRoot);
        unsigned long flags = MS_NOSUID;
        flags |= MS_NODEV;
        flags |= MS_NOEXEC;
        if (::mount("thimsy-shares", root.c_str(), "tmpfs", flags, "mode=0755,size=64k") != 0) {
            const int e = errno;
            *err = std::string("tmpfs on ") + kSharesRoot + ": " + strerror(e) +
                   (e == ENOENT ? " (the image has no /mnt/shares)" : "");
            return false;
        }
        unsigned long shared = MS_SHARED;
        if (::mount(nullptr, root.c_str(), nullptr, shared, nullptr) != 0) {
            ctx_.log(std::string("cannot make ") + kSharesRoot + " shared: " + strerror(errno) +
                     " (Nano sees shares only if / is shared)");
        }
        return true;
    }

    std::string mountInfo() override {
        std::string text;
        ctx_.sysfs().readAll(kMountInfo, &text);
        return text;
    }

    pid_t startMount(const Config& c, const std::string& mountPoint, DoneFn done) override {
        Attempt a;
        a.config = c;
        a.mountPoint = mountPoint;
        a.target = ctx_.path(mountPoint);
        a.mountInfoPath = ctx_.path(kMountInfo);
        a.fake = fake_;
        if (fake_) {
            a.mountTool = ctx_.tool("mount");
            a.root = ctx_.sysfs().root();
        }
        SpawnSpec s;
        // Never executed: preExec does the attempt and ends the child.
        s.argv = {"thimsy-share-mount"};
        s.logFile = ctx_.path(kLogFile);
        s.preExec = [a](std::string*) -> bool {
            runAttempt(a);   // [[noreturn]]: the child ends there
            return false;
        };
        return ctx_.spawn(std::move(s), [done](pid_t, int waitStatus) {
            bool ok = false;
            Error e = Error::Failed;
            resultFromExitCode(exitCodeOf(waitStatus), &ok, &e);
            if (done) done(ok, e);
        });
    }

    void cancel(pid_t pid) override {
        if (pid > 0) kill(-pid, SIGKILL);
    }

    bool unmount(const std::string& mountPoint, std::string* err) override {
        const std::string target = ctx_.path(mountPoint);
        if (fake_) {
            SpawnSpec s;
            s.argv = {ctx_.tool("umount"), "-l", target};
            if (!ctx_.sysfs().root().empty()) s.env.push_back("THIMSY_ROOT=" + ctx_.sysfs().root());
            const int st = runWait(s, kFakeToolTimeoutMs, err);
            rmdir(target.c_str());
            if (st != 0) {
                if (err->empty()) *err = "umount exited " + std::to_string(st);
                return false;
            }
            return true;
        }
        if (umount2(target.c_str(), MNT_DETACH) != 0 && errno != EINVAL && errno != ENOENT) {
            *err = strerror(errno);
            return false;
        }
        rmdir(target.c_str());
        return true;
    }

    NetState network() override {
        const Sysfs& fs = ctx_.sysfs();
        std::string route;
        std::string inet6;
        const bool haveRoute = fs.readAll("/proc/net/route", &route);
        const bool haveInet6 = fs.readAll("/proc/net/if_inet6", &inet6);
        return networkFrom(haveRoute ? &route : nullptr, haveInet6 ? &inet6 : nullptr,
                           [&fs](const std::string& iface) {
                               std::string st;
                               if (!fs.readLine("/sys/class/net/" + iface + "/operstate", &st)) return std::string();
                               return st;
                           });
    }

 private:
    Context& ctx_;
    const bool fake_;
};

}  // namespace

std::unique_ptr<ShareIo> makeShareIo(Context& ctx) {
    return std::unique_ptr<ShareIo>(new SystemShareIo(ctx));
}

}  // namespace shares
}  // namespace session
}  // namespace thimsy
