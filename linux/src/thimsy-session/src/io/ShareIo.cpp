// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/ShareIo.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/Module.h"
#include "io/Privileges.h"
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
constexpr const char kDevFuse[] = "/dev/fuse";
// Context::watchFd ids of the clients' status pipes: this + the slot.
constexpr int kStatusFdIdBase = 100;
// A server's name can have several addresses: how many are tried, and how long each has to answer.
constexpr size_t kMaxAddresses = 4;
constexpr int kAddressTimeoutMs = 3000;
// detachAside: how often it looks, how long the kernel has to take a mount off its folder, and how long
// a server that answers has for its goodbye (before a sleep, Wi-Fi goes off right after).
constexpr int kDetachStepMs = 5;
constexpr int kDetachMs = 2000;
constexpr int kGoodbyeMs = 300;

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

// makePrivateDir's walk: each part is made, then opened relative to the one before with O_NOFOLLOW.
// The last part's descriptor, or -1 with *err.
int openDirsNoFollow(const std::string& path, std::string* err) {
    if (path.empty() || path[0] != '/') {
        *err = path + " is not an absolute path";
        return -1;
    }
    int fd = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        const int e = errno;
        *err = std::string("cannot open /: ") + strerror(e);
        return -1;
    }
    size_t i = 1;
    while (i < path.size()) {
        size_t j = path.find('/', i);
        if (j == std::string::npos) j = path.size();
        const std::string name = path.substr(i, j - i);
        const std::string sofar = path.substr(0, j);
        i = j + 1;
        if (name.empty() || name == ".") continue;
        if (name == "..") {
            close(fd);
            *err = path + " has a .. in it";
            return -1;
        }
        if (mkdirat(fd, name.c_str(), 0755) != 0 && errno != EEXIST) {
            const int e = errno;
            close(fd);
            *err = "cannot make " + sofar + ": " + strerror(e);
            return -1;
        }
        const int next = openat(fd, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        const int e = errno;
        close(fd);
        if (next < 0) {
            if (e == ELOOP || e == ENOTDIR) {
                *err = sofar + " is a link or not a folder";
            } else {
                *err = "cannot open " + sofar + ": " + strerror(e);
            }
            return -1;
        }
        fd = next;
    }
    return fd;
}

// For a child that never execs: the session's descriptors, which O_CLOEXEC does not close here. A client's
// /dev/fuse kept open by another share's child would keep a dead client's mount hanging instead of failing.
void closeInherited() {
    for (int fd = 3; fd < 1024; ++fd) close(fd);
}

// The server's numeric addresses: a literal as it is; else getaddrinfo's answers, IPv4 first, at most
// kMaxAddresses. *gaiError: getaddrinfo's code when it failed.
bool resolveHost(const std::string& host, std::vector<std::string>* addresses, int* gaiError) {
    addresses->clear();
    unsigned char probe[sizeof(struct in6_addr)];
    if (inet_pton(AF_INET, host.c_str(), probe) == 1 || inet_pton(AF_INET6, host.c_str(), probe) == 1) {
        addresses->push_back(host);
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
    for (const int family : {AF_INET, AF_INET6}) {
        for (const struct addrinfo* a = res; a != nullptr; a = a->ai_next) {
            if (a->ai_family != family || addresses->size() >= kMaxAddresses) continue;
            const void* src = nullptr;
            if (family == AF_INET) {
                src = &reinterpret_cast<const struct sockaddr_in*>(a->ai_addr)->sin_addr;
            } else {
                src = &reinterpret_cast<const struct sockaddr_in6*>(a->ai_addr)->sin6_addr;
            }
            char text[INET6_ADDRSTRLEN] = {};
            if (inet_ntop(family, src, text, sizeof text) != nullptr) addresses->push_back(text);
        }
    }
    freeaddrinfo(res);
    if (addresses->empty()) {
        *gaiError = EAI_FAIL;
        return false;
    }
    return true;
}

// Whether something accepts a connection at address:port within timeoutMs.
bool answers(const std::string& address, int port, int timeoutMs) {
    struct sockaddr_in v4;
    struct sockaddr_in6 v6;
    memset(&v4, 0, sizeof v4);
    memset(&v6, 0, sizeof v6);
    const struct sockaddr* to = nullptr;
    socklen_t len = 0;
    if (inet_pton(AF_INET, address.c_str(), &v4.sin_addr) == 1) {
        v4.sin_family = AF_INET;
        v4.sin_port = htons(static_cast<uint16_t>(port));
        to = reinterpret_cast<const struct sockaddr*>(&v4);
        len = sizeof v4;
    } else if (inet_pton(AF_INET6, address.c_str(), &v6.sin6_addr) == 1) {
        v6.sin6_family = AF_INET6;
        v6.sin6_port = htons(static_cast<uint16_t>(port));
        to = reinterpret_cast<const struct sockaddr*>(&v6);
        len = sizeof v6;
    } else {
        return false;
    }
    const int fd = socket(to->sa_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    bool ok = connect(fd, to, len) == 0;
    if (!ok && errno == EINPROGRESS) {
        struct pollfd p;
        p.fd = fd;
        p.events = POLLOUT;
        p.revents = 0;
        int e = 0;
        socklen_t n = sizeof e;
        ok = poll(&p, 1, timeoutMs) == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &n) == 0 && e == 0;
    }
    close(fd);
    return ok;
}

// More mounts than ever stand on one folder: an end for takeDown's and detachAside's loops.
constexpr int kMaxStacked = 16;

// Takes down everything mounted at target, lazily (files that are open keep working until they are
// closed), and removes the folder. All of it: of two mounts on one folder the first would show again
// under the second. umountTool: fake hardware's umount, given root as THIMSY_ROOT; "" on a device, where
// umount2 can wait for minutes on a server that has gone (detachAside): only for an attempt's child.
bool takeDown(const std::string& target, const std::string& umountTool, const std::string& root, std::string* err) {
    if (!umountTool.empty()) {
        SpawnSpec s;
        s.argv = {umountTool, "-l", target};
        if (!root.empty()) s.env.push_back("THIMSY_ROOT=" + root);
        const int st = runWait(s, kFakeToolTimeoutMs, err);
        rmdir(target.c_str());
        if (st != 0) {
            if (err->empty()) *err = "umount exited " + std::to_string(st);
            return false;
        }
        return true;
    }
    for (int i = 0; i < kMaxStacked; i++) {
        if (umount2(target.c_str(), MNT_DETACH) == 0) continue;
        if (errno != EINVAL && errno != ENOENT) {
            *err = strerror(errno);
            return false;
        }
        rmdir(target.c_str());   // nothing is mounted there (any more)
        return true;
    }
    *err = "more than " + std::to_string(kMaxStacked) + " mounts on it";
    return false;
}

// What one attempt needs, copied into the child before fork.
struct Attempt {
    Config config;
    std::string mountPoint;      // /mnt/shares/<name>, as the mount table names it
    std::string target;          // where to mount: the root + mountPoint
    std::string mountInfoPath;   // the root + /proc/self/mountinfo
    bool fake = false;
    std::string mountTool;       // fake hardware: the tool directory's mount
    std::string umountTool;      // and umount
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
    closeInherited();
    const Config& c = a.config;
    std::string info;
    // A mount the session lost track of (an attempt it gave up on that went through after all, one
    // that could not be taken down): it may be another server's, since the share can have been edited
    // since. Taken down, never kept as this share and never mounted over.
    if (readFile(a.mountInfoPath, &info) && mountInfoHas(info, a.mountPoint)) {
        std::string err;
        if (!takeDown(a.target, a.umountTool, a.root, &err)) {
            childSay("cannot take down what is mounted at " + a.mountPoint + ": " + err);
            _exit(exitCodeFor(false, Error::Failed));
        }
        childSay("took down what was mounted at " + a.mountPoint);
    }
    if (mkdir(a.target.c_str(), 0755) != 0 && errno != EEXIST) {
        childSay("cannot make " + a.mountPoint + ": " + strerror(errno));
        _exit(exitCodeFor(false, Error::Failed));
    }
    std::vector<std::string> addresses;
    int gai = 0;
    if (!resolveHost(c.host, &addresses, &gai)) {
        childSay("share " + std::to_string(c.slot) + ": cannot find " + c.host + ": " + gai_strerror(gai));
        rmdir(a.target.c_str());
        _exit(exitCodeFor(false, classifyResolveError(gai)));
    }
    const std::string address = firstAnswering(addresses, servicePort(c), kAddressTimeoutMs);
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

// One line to the attempts' log from the session itself (a thimsy-sharefs mount is made here, not
// in a child).
void appendLog(const std::string& path, const std::string& s) {
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return;
    const std::string line = "share-mount: " + s + "\n";
    ssize_t n = write(fd, line.data(), line.size());
    (void)n;
    close(fd);
}

void closeFd(int* fd) {
    if (*fd >= 0) close(*fd);
    *fd = -1;
}

// In a child before exec: each (from, to) pair's descriptor becomes number to. Each is copied to a
// free number first, so a source that is another pair's target is not overwritten; dup2 then
// leaves the targets open across exec (it clears FD_CLOEXEC), and the copies close at exec.
bool placeFds(const std::vector<std::pair<int, int>>& moves, std::string* err) {
    std::vector<std::pair<int, int>> copies;
    for (const auto& m : moves) {
        const int t = fcntl(m.first, F_DUPFD_CLOEXEC, 10);
        if (t < 0) {
            *err = std::string("dup: ") + strerror(errno);
            return false;
        }
        copies.emplace_back(t, m.second);
    }
    for (const auto& m : copies) {
        if (dup2(m.first, m.second) < 0) {
            *err = std::string("dup2: ") + strerror(errno);
            return false;
        }
    }
    for (const auto& m : copies) close(m.first);
    return true;
}

// Signals a child's process group, or the child alone while it has not made its group yet (it does so
// itself after the fork, so a signal right after a start would otherwise reach nobody).
void signalChild(pid_t pid, int sig) {
    if (kill(-pid, sig) != 0) kill(pid, sig);
}

class SystemShareIo : public ShareIo {
 public:
    explicit SystemShareIo(Context& ctx) : ctx_(ctx), fake_(ctx.fakeHw()) {}
    ~SystemShareIo() override {
        for (auto& e : clients_) closeAll(e.second);
    }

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

    pid_t startMount(const Config& c, const std::string& mountPoint, DoneFn done, LostFn lost) override {
        if (usesFuseClient(c.kind)) return startClient(c, mountPoint, std::move(done), std::move(lost));
        Attempt a;
        a.config = c;
        a.mountPoint = mountPoint;
        a.target = ctx_.path(mountPoint);
        a.mountInfoPath = ctx_.path(kMountInfo);
        a.fake = fake_;
        if (fake_) {
            a.mountTool = ctx_.tool("mount");
            a.umountTool = ctx_.tool("umount");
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
        if (pid <= 0) return;
        // A client given up on is never mounted for, even when its "probed" is read before its
        // exit is reaped (CU-WEBDAV-14). Its done still runs at the exit.
        for (auto& e : clients_) {
            if (e.second.pid == pid && e.second.phase == Phase::Probing) e.second.cancelled = true;
        }
        signalChild(pid, SIGKILL);
    }

    bool unmount(const std::string& mountPoint, std::string* err) override {
        // The client serving it is no longer the slot's: its end is not a loss. It ends on its own
        // once the kernel lets go of the mount (its last open file closed).
        for (auto& e : clients_) {
            if (e.second.mountPoint == mountPoint && e.second.phase == Phase::Mounted) e.second.phase = Phase::Detached;
        }
        const std::string target = ctx_.path(mountPoint);
        if (fake_) return takeDown(target, ctx_.tool("umount"), ctx_.sysfs().root(), err);
        const bool ok = detachAside([this, &mountPoint] { return mountCount(mountInfo(), mountPoint); },
                                    [&target] { return umount2(target.c_str(), MNT_DETACH) == 0 ? 0 : errno; }, err);
        if (ok) rmdir(target.c_str());
        return ok;
    }

    bool fuseClientAvailable() override {
        if (access(ctx_.tool(kFuseClientPath).c_str(), X_OK) != 0) return false;
        return fake_ || access(ctx_.path(kDevFuse).c_str(), R_OK | W_OK) == 0;
    }

    void fdReady(int fd, int) override {
        for (auto& e : clients_) {
            Client& cl = e.second;
            if (cl.statusFd != fd) continue;
            bool eof = false;
            char buf[256];
            for (;;) {
                const ssize_t n = read(fd, buf, sizeof buf);
                if (n > 0) {
                    cl.status.append(buf, static_cast<size_t>(n));
                    // Only its first line matters; a client that keeps talking is not stored.
                    if (cl.status.size() > 4096) cl.status.erase(0, cl.status.size() - 4096);
                    continue;
                }
                if (n < 0 && errno == EINTR) continue;
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
                eof = true;   // the client closed it (or ended): its exit status says the rest
                break;
            }
            if (eof) {
                ctx_.unwatchFd(cl.statusFd);
                closeFd(&cl.statusFd);
            }
            if (cl.phase == Phase::Probing && !cl.cancelled && clientProbed(cl.status)) mountClient(cl);
            return;
        }
    }

    void stopClients() override {
        for (auto& e : clients_) {
            Client& cl = e.second;
            if (cl.pid > 0) signalChild(cl.pid, SIGTERM);
            cl.phase = Phase::Done;   // the module has stopped: nothing more is reported
            if (cl.statusFd >= 0) ctx_.unwatchFd(cl.statusFd);
            closeAll(cl);
        }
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
    // A thimsy-sharefs client: Probing until the session mounted for it, Mounted while its mount is
    // the slot's, Detached once unmount took that mount down, Done once it was reported.
    enum class Phase { Probing, Mounted, Detached, Done };
    struct Client {
        int slot = 0;
        std::string mountPoint;   // /mnt/shares/<name>
        std::string target;       // under the root
        FuseClient plan;
        pid_t pid = -1;
        int fuseFd = -1;          // the session's copy of the opened /dev/fuse, until the mount
        int statusFd = -1;        // the client's status pipe (read end, non-blocking, watched)
        int goFd = -1;            // the session's "go" pipe (write end)
        std::string status;
        Phase phase = Phase::Probing;
        bool cancelled = false;   // cancel ran while it was Probing: killed, never mounted for
        DoneFn done;
        LostFn lost;
    };

    static void closeAll(Client& cl) {
        closeFd(&cl.fuseFd);
        closeFd(&cl.statusFd);
        closeFd(&cl.goFd);
    }

    pid_t startClient(const Config& c, const std::string& mountPoint, DoneFn done, LostFn lost) {
        const FuseClient plan = fuseClient(c);
        const std::string tag = "share " + std::to_string(c.slot);
        if (plan.args.empty()) {
            ctx_.log(tag + ": " + configProblem(c, true));
            return -1;
        }
        const std::string target = ctx_.path(mountPoint);
        // A mount left at the folder (a client before this one that died, a session before): down
        // first, lazily, so a dead FUSE mount cannot hide the new one.
        // The folder itself is made only once the client reached the server (mountClient), so a
        // share that cannot connect never shows as an empty folder (CU-WEBDAV-13); an empty one
        // left by a session before goes now (rmdir takes nothing else).
        if (mountInfoHas(mountInfo(), mountPoint)) {
            std::string err;
            if (!unmount(mountPoint, &err)) {   // never mounted over
                ctx_.log(tag + ": cannot take down what is mounted at " + mountPoint + ": " + err);
                return -1;
            }
        } else {
            rmdir(target.c_str());
        }
        Client cl;
        cl.slot = c.slot;
        cl.mountPoint = mountPoint;
        cl.target = target;
        cl.plan = plan;
        cl.done = std::move(done);
        cl.lost = std::move(lost);
        // Fake hardware has no FUSE: the stand-in gets /dev/null in its place.
        cl.fuseFd = open(fake_ ? "/dev/null" : ctx_.path(kDevFuse).c_str(), O_RDWR | O_CLOEXEC);
        int pw[2] = {-1, -1};
        int st[2] = {-1, -1};
        int go[2] = {-1, -1};
        if (cl.fuseFd < 0 || pipe2(pw, O_CLOEXEC) != 0 || pipe2(st, O_CLOEXEC) != 0 || pipe2(go, O_CLOEXEC) != 0) {
            ctx_.log(tag + ": cannot start thimsy-sharefs: " + strerror(errno));
            for (int fd : {cl.fuseFd, pw[0], pw[1], st[0], st[1], go[0], go[1]}) {
                if (fd >= 0) close(fd);
            }
            return -1;
        }
        // The password (at most 45 bytes, Nano's limit) fits the pipe's buffer: written whole now,
        // and the end closed, so the client reads it to its end and it never shows in an argument.
        size_t off = 0;
        while (off < c.password.size()) {
            const ssize_t n = write(pw[1], c.password.data() + off, c.password.size() - off);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            off += static_cast<size_t>(n);
        }
        close(pw[1]);
        fcntl(st[0], F_SETFL, fcntl(st[0], F_GETFL) | O_NONBLOCK);

        SpawnSpec s;
        s.argv.push_back(ctx_.tool(kFuseClientPath));
        const std::string spool = ctx_.path(plan.spoolDir);
        for (size_t i = 0; i < plan.args.size(); i++) {
            const bool spoolValue = i > 0 && plan.args[i - 1] == "--spool-dir";
            s.argv.push_back(spoolValue ? spool : plan.args[i]);
        }
        s.logFile = ctx_.path(kLogFile);
        s.newSession = true;   // its own group: cancel and stopClients signal it whole
        const int fuseFd = cl.fuseFd;
        const int pwRead = pw[0];
        const int stWrite = st[1];
        const int goRead = go[0];
        const bool fake = fake_;
        s.preExec = [fuseFd, pwRead, stWrite, goRead, fake, spool](std::string* err) -> bool {
            // The spool folder: where the client keeps a file being written until it is sent.
            // Leftovers of a client before are its own to clear. On a device this runs as root:
            // no link is followed, and the owner and mode are set on the folder's descriptor.
            if (fake) {
                if (!makeDirs(spool)) {
                    const int e = errno;
                    *err = "cannot make " + spool + ": " + strerror(e);
                    return false;
                }
            } else {
                if (!makePrivateDir(spool, kNanoUid, kNanoGid, err)) return false;
            }
            if (!placeFds({{fuseFd, kFuseFd}, {pwRead, kPasswordFd}, {stWrite, kStatusFd}, {goRead, kGoFd}}, err))
                return false;
            // Nano, with no other groups and no way back to more: the session is root, the client
            // never is.
            return fake || dropPrivileges(true, kNanoUid, kNanoGid, err);
        };
        const unsigned id = nextClient_++;
        cl.pid = ctx_.spawn(std::move(s), [this, id](pid_t, int waitStatus) { clientExited(id, waitStatus); });
        close(pw[0]);
        close(st[1]);
        close(go[0]);
        cl.statusFd = st[0];
        cl.goFd = go[1];
        if (cl.pid < 0) {
            ctx_.log(tag + ": cannot start thimsy-sharefs");
            closeAll(cl);
            return -1;
        }
        if (!ctx_.watchFd(cl.statusFd, kStatusFdIdBase + c.slot)) {
            // Its "probed" would never be seen: no client rather than one that waits for nothing.
            ctx_.log(tag + ": cannot watch thimsy-sharefs's status");
            signalChild(cl.pid, SIGKILL);
            cl.phase = Phase::Done;
            closeAll(cl);
            clients_[id] = std::move(cl);   // until its exit is reaped
            return -1;
        }
        appendLog(ctx_.path(kLogFile), tag + ": thimsy-sharefs (pid " + std::to_string(cl.pid) + ") reaching " +
                                           plan.what + " " + plan.source);
        const pid_t pid = cl.pid;
        clients_[id] = std::move(cl);
        return pid;
    }

    // The client reached the server: the session mounts its file system, then lets it serve.
    void mountClient(Client& cl) {
        const std::string tag = "share " + std::to_string(cl.slot);
        int err = 0;
        if (mkdir(cl.target.c_str(), 0755) != 0 && errno != EEXIST) {
            err = errno;
        } else if (fake_) {
            SpawnSpec s;
            std::string opts = fuseMountData(kFuseFd);
            if ((cl.plan.flags & MS_RDONLY) != 0) opts += ",ro";
            s.argv = {ctx_.tool("mount"), "-t", kFuseFsType, "-o", opts, cl.plan.source, cl.target};
            if (!ctx_.sysfs().root().empty()) s.env.push_back("THIMSY_ROOT=" + ctx_.sysfs().root());
            s.newSession = false;
            const int st = runWait(s, kFakeToolTimeoutMs);
            err = st == 0 ? 0 : (st > 0 && st < 126 ? st : EIO);
        } else {
            // Does not wait on the client: the kernel queues its first request (FUSE_INIT) on the
            // descriptor, which the client reads once it has the "go".
            const std::string data = fuseMountData(cl.fuseFd);
            if (::mount(cl.plan.source.c_str(), cl.target.c_str(), kFuseFsType, cl.plan.flags, data.c_str()) != 0)
                err = errno;
        }
        closeFd(&cl.fuseFd);   // the mount holds the connection now; the client has its own copy
        if (err != 0) {
            appendLog(ctx_.path(kLogFile), tag + ": " + cl.plan.what + " " + cl.plan.source + ": the FUSE mount at " +
                                               cl.mountPoint + " failed: " + strerror(err));
            closeFd(&cl.goFd);   // no "go": the client ends on its own
            cl.phase = Phase::Done;
            rmdir(cl.target.c_str());
            if (cl.done) cl.done(false, Error::Failed);
            return;
        }
        static const char kGo[] = "go\n";
        ssize_t n = write(cl.goFd, kGo, sizeof kGo - 1);
        (void)n;
        closeFd(&cl.goFd);
        cl.phase = Phase::Mounted;
        appendLog(ctx_.path(kLogFile), tag + ": " + cl.plan.what + " " + cl.plan.source + " mounted at " + cl.mountPoint);
        if (cl.done) cl.done(true, Error::None);
    }

    void clientExited(unsigned id, int waitStatus) {
        auto it = clients_.find(id);
        if (it == clients_.end()) return;
        Client cl = std::move(it->second);
        clients_.erase(it);
        if (cl.statusFd >= 0) ctx_.unwatchFd(cl.statusFd);
        closeAll(cl);
        bool ok = false;
        Error e = Error::Failed;
        resultFromExitCode(exitCodeOf(waitStatus), &ok, &e);
        const std::string tag = "share " + std::to_string(cl.slot);
        switch (cl.phase) {
            case Phase::Probing:
                // It ended before the server answered: its exit code says why (it logged the rest).
                if (ok) e = Error::Failed;
                appendLog(ctx_.path(kLogFile), tag + ": thimsy-sharefs ended before " + cl.mountPoint +
                                                   " was mounted (" + errorKey(e) + ")");
                // No folder to remove: it is made only at the mount (mountClient).
                if (cl.done) cl.done(false, e);
                break;
            case Phase::Mounted:
                // Its mount is still the slot's, and dead now (every access fails at once).
                appendLog(ctx_.path(kLogFile), tag + ": thimsy-sharefs serving " + cl.mountPoint + " ended (" +
                                                   (ok ? std::string("exit 0") : std::string(errorKey(e))) + ")");
                if (cl.lost) cl.lost(cl.mountPoint, ok ? Error::None : e);
                break;
            case Phase::Detached:
            case Phase::Done:
                break;
        }
    }

    Context& ctx_;
    const bool fake_;
    std::map<unsigned, Client> clients_;   // by id, until reaped
    unsigned nextClient_ = 1;
};

}  // namespace

bool makePrivateDir(const std::string& path, uid_t uid, gid_t gid, std::string* err) {
    const int fd = openDirsNoFollow(path, err);
    if (fd < 0) return false;
    // On the descriptor, not the name: the folder that was opened, whatever the name leads to now.
    const int e = fchown(fd, uid, gid) == 0 && fchmod(fd, 0700) == 0 ? 0 : errno;
    close(fd);
    if (e != 0) *err = "cannot give " + path + " to user " + std::to_string(uid) + ": " + strerror(e);
    return e == 0;
}

bool detachAside(const std::function<int()>& mounts, const std::function<int()>& detach, std::string* err) {
    for (int i = 0; i < kMaxStacked; i++) {
        const int before = mounts();
        if (before <= 0) return true;
        SpawnSpec s;
        // Never executed: preExec does the work and ends the child.
        s.argv = {"thimsy-share-umount"};
        s.preExec = [&detach](std::string*) -> bool {
            closeInherited();
            _exit(detach());
        };
        const pid_t pid = spawn(s, err);
        if (pid < 0) return false;
        int st = 0;
        bool ended = false;
        bool off = false;
        for (int waited = 0;; waited += kDetachStepMs) {
            ended = waitpid(pid, &st, WNOHANG) == pid;
            off = mounts() < before;
            if (ended || waited >= (off ? kGoodbyeMs : kDetachMs)) break;
            poll(nullptr, 0, kDetachStepMs);
        }
        // Not ended: it still waits on the server. The session reaps it whenever it ends.
        if (off) continue;
        const int code = ended ? exitCodeOf(st) : -1;
        *err = code > 0 ? strerror(code) : "the kernel has not let go of it";
        return false;
    }
    *err = "more than " + std::to_string(kMaxStacked) + " mounts on it";
    return false;
}

std::string firstAnswering(const std::vector<std::string>& addresses, int port, int timeoutMs) {
    if (addresses.empty()) return std::string();
    if (addresses.size() > 1) {
        for (const std::string& a : addresses) {
            if (answers(a, port, timeoutMs)) return a;
        }
    }
    return addresses.front();
}

std::unique_ptr<ShareIo> makeShareIo(Context& ctx) {
    return std::unique_ptr<ShareIo>(new SystemShareIo(ctx));
}

}  // namespace shares
}  // namespace session
}  // namespace thimsy
