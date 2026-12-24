// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Proc.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <sstream>

#include "thimsy/atomic_file.h"

#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif

extern char** environ;

namespace thimsy {
namespace stage {
namespace {

void childWrite(int fd, const std::string& s) {
    ssize_t n = write(fd, s.data(), s.size());
    (void)n;
}

// The child's log, appended: never through a link (the overlay's and rescue's logs live in nano's
// own folder, where a link can be planted), and never waiting on a FIFO planted there either
// (O_NONBLOCK, then only a regular file or a device like /dev/null is kept, flag cleared).
// -1 when it cannot be opened; the caller falls back to /dev/null.
int openLog(const std::string& path) {
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !(S_ISREG(st.st_mode) || S_ISCHR(st.st_mode))) {
        close(fd);
        return -1;
    }
    const int flags = fcntl(fd, F_GETFL);
    if (flags >= 0) fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    return fd;
}

}  // namespace

pid_t spawnChild(const ChildSpec& spec, std::string* err) {
    if (spec.argv.empty()) {
        if (err) *err = "nothing to run";
        return -1;
    }
    // Everything the child needs is built before fork.
    std::vector<std::string> envStore;
    for (char** e = environ; e && *e; ++e) {
        const std::string kv = *e;
        bool replaced = false;
        for (const std::string& x : spec.env) {
            const size_t eq = x.find('=');
            if (eq != std::string::npos && kv.compare(0, eq + 1, x, 0, eq + 1) == 0) replaced = true;
        }
        if (!replaced) envStore.push_back(kv);
    }
    for (const std::string& x : spec.env) envStore.push_back(x);
    std::vector<char*> envp;
    for (std::string& s : envStore) envp.push_back(&s[0]);
    envp.push_back(nullptr);
    std::vector<std::string> argStore = spec.argv;
    std::vector<char*> argv;
    for (std::string& s : argStore) argv.push_back(&s[0]);
    argv.push_back(nullptr);
    const std::string logFile = spec.logFile.empty() ? std::string("/dev/null") : spec.logFile;

    pid_t pid = fork();
    if (pid < 0) {
        if (err) *err = std::string("fork: ") + strerror(errno);
        return -1;
    }
    if (pid > 0) return pid;

    // The child. The descriptor it keeps moves above stdio first, so the dup2s below cannot close it.
    const int keep = spec.keepFd >= 0 && spec.keepAs >= 0 ? fcntl(spec.keepFd, F_DUPFD_CLOEXEC, 64) : -1;
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, nullptr);
    for (int s : {SIGCHLD, SIGTERM, SIGINT, SIGHUP, SIGPIPE}) signal(s, SIG_DFL);
    setsid();
    int in = open("/dev/null", O_RDONLY | O_CLOEXEC);
    int out = openLog(logFile);
    if (out < 0) out = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (in >= 0) dup2(in, 0);
    if (out >= 0) {
        dup2(out, 1);
        dup2(out, 2);
    }
    if (in > 2) ::close(in);
    if (out > 2) ::close(out);
    if (keep >= 0) dup2(keep, spec.keepAs);   // dup2 clears close-on-exec on the copy
    environ = envp.data();
    execvp(argv[0], argv.data());
    childWrite(2, "thimsy-stage: exec " + spec.argv[0] + ": " + strerror(errno) + "\n");
    _exit(127);
}

int pidfdOpen(pid_t pid) {
    long fd = syscall(SYS_pidfd_open, pid, 0);
    if (fd < 0) return -1;
    fcntl(static_cast<int>(fd), F_SETFD, FD_CLOEXEC);
    return static_cast<int>(fd);
}

std::string connectorStatusPath(const std::string& sysfsRoot, const std::string& connector) {
    if (connector.empty()) return {};
    const std::string dir = sysfsRoot + "/class/drm";
    DIR* d = opendir(dir.c_str());
    if (!d) return {};
    std::vector<std::string> names;
    while (struct dirent* e = readdir(d)) {
        const std::string name = e->d_name;
        const std::string suffix = "-" + connector;
        // card<N>-<connector>, nothing else (card0-HDMI-A-1 for HDMI-A-1, not card0-HDMI-A-11).
        if (name.compare(0, 4, "card") != 0 || name.size() <= suffix.size() + 4) continue;
        if (name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
        const std::string num = name.substr(4, name.size() - suffix.size() - 4);
        if (num.empty() || num.find_first_not_of("0123456789") != std::string::npos) continue;
        names.push_back(name);
    }
    closedir(d);
    if (names.empty()) return {};
    std::sort(names.begin(), names.end());
    return dir + "/" + names.front() + "/status";
}

int64_t parseStatTicks(const std::string& text) {
    const size_t close = text.rfind(')');
    if (close == std::string::npos) return -1;
    std::istringstream in(text.substr(close + 1));
    std::string skipped;
    for (int field = 3; field < 14; ++field) {   // state (3) to cmajflt (13)
        if (!(in >> skipped)) return -1;
    }
    int64_t utime = -1, stime = -1;
    if (!(in >> utime >> stime) || utime < 0 || stime < 0) return -1;
    return utime + stime;
}

int64_t processCpuUsec(pid_t pid) {
    std::string text;
    if (pid <= 0 || !readFile("/proc/" + std::to_string(pid) + "/stat", &text)) return -1;
    const int64_t ticks = parseStatTicks(text);
    const long hz = sysconf(_SC_CLK_TCK);
    return ticks < 0 || hz <= 0 ? -1 : ticks * (1000000 / hz);
}

bool connectorConnected(const std::string& statusPath) {
    std::string s;
    if (statusPath.empty() || !readFile(statusPath, &s)) return false;
    return s.compare(0, 9, "connected") == 0;
}

std::vector<std::string> splitWords(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : line) {
        if (c == ' ' || c == '\t') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

std::string todayDate() {
    time_t t = time(nullptr);
    struct tm tmv;
    if (!localtime_r(&t, &tmv)) return "0000-00-00";
    char buf[16];
    strftime(buf, sizeof buf, "%Y-%m-%d", &tmv);
    return buf;
}

}  // namespace stage
}  // namespace thimsy
