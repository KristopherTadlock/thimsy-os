// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Proc.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <cstdio>
#include <string>

#include "thimsy/atomic_file.h"
#include "thimsy/session_weight.h"

#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif
#ifndef SYS_ioprio_set
#if defined(__aarch64__)
#define SYS_ioprio_set 30
#elif defined(__x86_64__)
#define SYS_ioprio_set 251
#endif
#endif

extern char** environ;

namespace thimsy {
namespace session {
namespace {

void childWrite(int fd, const std::string& s) {
    ssize_t n = write(fd, s.data(), s.size());
    (void)n;
}

// The child's log, appended: never through a link (Nano's logs live in nano's own folder now,
// where a link can be planted), and never waiting on a FIFO planted there either (O_NONBLOCK,
// then only a regular file or a device like /dev/null is kept, with the flag cleared again).
// With create false a missing log is not made (SpawnSpec::logMustExist). -1 when it cannot be
// opened; the caller falls back to /dev/null.
int openLog(const std::string& path, bool create) {
    const int how = O_WRONLY | (create ? O_CREAT : 0) | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC;
    const int fd = open(path.c_str(), how, 0644);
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

pid_t spawn(const SpawnSpec& spec, std::string* err) {
    if (spec.argv.empty()) {
        if (err) *err = "nothing to run";
        return -1;
    }
    // Everything the child needs is built before fork.
    std::vector<std::string> envStore;
    for (char** e = environ; e && *e; ++e) {
        std::string kv = *e;
        bool overridden = false;
        for (const std::string& x : spec.env) {
            size_t eq = x.find('=');
            if (eq != std::string::npos && kv.compare(0, eq + 1, x, 0, eq + 1) == 0) overridden = true;
        }
        if (!overridden) envStore.push_back(kv);
    }
    for (const std::string& x : spec.env) envStore.push_back(x);
    std::vector<char*> envp;
    for (std::string& s : envStore) envp.push_back(&s[0]);
    envp.push_back(nullptr);
    std::vector<std::string> argStore = spec.argv;
    std::vector<char*> argv;
    for (std::string& s : argStore) argv.push_back(&s[0]);
    argv.push_back(nullptr);
    std::string logFile = spec.logFile.empty() ? std::string("/dev/null") : spec.logFile;
    const bool createLog = !spec.logMustExist;
    const int sessionNice = spec.sessionNice ? spec.sessionNice : spec.nice;
    const std::string sessionNiceText = std::to_string(sessionNice);
    const std::string sessionNiceFile = spec.procRoot + kOwnSessionWeight;

    pid_t pid = fork();
    if (pid < 0) {
        if (err) *err = std::string("fork: ") + strerror(errno);
        return -1;
    }
    if (pid > 0) return pid;

    // The child. The session blocks the signals it reads through signalfd; undo that.
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, nullptr);
    for (int s : {SIGCHLD, SIGTERM, SIGINT, SIGHUP, SIGPIPE}) signal(s, SIG_DFL);
    // Only for a session of its own: the parent's is the session program's, whose share stays.
    if (spec.newSession && setsid() != -1 && sessionNice) {
        writeSessionNice(sessionNiceFile.c_str(), sessionNiceText.c_str());
    }
    // O_CLOEXEC, so the originals never reach the program (dup2's copies on 0-2 are inheritable).
    int in = open("/dev/null", O_RDONLY | O_CLOEXEC);
    int out = openLog(logFile, createLog);
    if (out < 0) out = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (in >= 0) dup2(in, 0);
    if (out >= 0) {
        dup2(out, 1);
        dup2(out, 2);
    }
    if (in > 2) close(in);
    if (out > 2) close(out);
    if (spec.nice) {
        errno = 0;
        int r = nice(spec.nice);
        (void)r;
    }
    if (spec.oomScoreAdj) {
        int fd = open("/proc/self/oom_score_adj", O_WRONLY);
        if (fd >= 0) {
            childWrite(fd, std::to_string(spec.oomScoreAdj));
            close(fd);
        }
    }
#ifdef SYS_ioprio_set
    if (spec.ioprioIdle || spec.ioprioLast) {
        // IOPRIO_WHO_PROCESS, this process: the idle class (3), or best-effort (2) level 7.
        syscall(SYS_ioprio_set, 1, 0, spec.ioprioLast ? 3 << 13 : (2 << 13) | 7);
    }
#endif
    if (spec.preExec) {
        std::string why;
        if (!spec.preExec(&why)) {
            childWrite(2, "thimsy-session: not starting " + spec.argv[0] + ": " + why + "\n");
            _exit(126);
        }
    }
    environ = envp.data();
    execvp(argv[0], argv.data());
    childWrite(2, "thimsy-session: exec " + spec.argv[0] + ": " + strerror(errno) + "\n");
    _exit(127);
}

bool setSessionNice(pid_t pid, int nice, const std::string& procRoot) {
    // A child that has not come to its setsid yet is still in this program's own session.
    return pid > 0 && getsid(pid) == pid &&
           thimsy::setSessionNice(procRoot.c_str(), std::to_string(pid).c_str(), nice);
}

void closeInherited() {
    for (int fd = 3; fd < 1024; ++fd) close(fd);
}

int exitCodeOf(int st) {
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    return -1;
}

bool waitChild(pid_t pid, int timeoutMs, int* status) {
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    int fd = -1;
    bool asked = false, ready = false;
    const auto done = [&fd](bool ended) {
        if (fd >= 0) close(fd);
        return ended;
    };
    for (;;) {
        int st = 0;
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) {
            *status = st;
            return done(true);
        }
        if (r < 0 && errno != EINTR) {
            *status = -1;
            return done(true);
        }
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long ms = (now.tv_sec - start.tv_sec) * 1000 + (now.tv_nsec - start.tv_nsec) / 1000000;
        if (timeoutMs >= 0 && ms > timeoutMs) return done(false);
        if (!asked) {   // not collected yet, so the number still is the child's
            asked = true;
            fd = pidfdOpen(pid);
        }
        if (ready) {   // ended, and still nothing to collect (a debugger has it): look now and then
            close(fd);
            fd = -1;
            ready = false;
        }
        if (fd < 0) {
            poll(nullptr, 0, 5);
            continue;
        }
        struct pollfd p = {fd, POLLIN, 0};
        ready = poll(&p, 1, timeoutMs < 0 ? -1 : static_cast<int>(timeoutMs - ms) + 1) > 0;
    }
}

int runWait(const SpawnSpec& spec, int timeoutMs, std::string* err) {
    pid_t pid = spawn(spec, err);
    if (pid < 0) return -1;
    int st = 0;
    if (waitChild(pid, timeoutMs, &st)) {
        if (st == -1) return -1;
        return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
    }
    // The group is there only once the child has called setsid().
    if (!spec.newSession || kill(-pid, SIGKILL) != 0) kill(pid, SIGKILL);
    if (err) *err = "timed out";
    if (!waitChild(pid, kKillWaitMs, &st) && err) *err = "timed out, and it does not end";
    return 128 + SIGKILL;
}

bool alive(pid_t pid) {
    if (pid <= 0) return false;
    if (kill(pid, 0) == 0) return true;
    return errno == EPERM;
}

std::string lastLogLine(const std::string& path) {
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return "";
    char buf[4096];
    struct stat st;
    ssize_t n = -1;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
        const off_t size = static_cast<off_t>(sizeof buf);
        n = pread(fd, buf, sizeof buf, st.st_size > size ? st.st_size - size : 0);
    }
    close(fd);
    if (n <= 0) return "";
    std::string text(buf, static_cast<size_t>(n));
    const size_t end = text.find_last_not_of(" \t\r\n");
    if (end == std::string::npos) return "";
    text.resize(end + 1);
    const size_t nl = text.find_last_of('\n');
    if (nl != std::string::npos) text.erase(0, nl + 1);
    if (text.size() > 300) text.resize(300);
    for (char& c : text) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
    }
    return text;
}

off_t logSize(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) ? st.st_size : 0;
}

std::string logSince(const std::string& path, off_t from, size_t max) {
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return "";
    std::string text;
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
        if (from < 0 || from > st.st_size) from = 0;
        if (st.st_size - from > static_cast<off_t>(max)) from = st.st_size - static_cast<off_t>(max);
        text.resize(static_cast<size_t>(st.st_size - from));
        const ssize_t n = text.empty() ? 0 : pread(fd, &text[0], text.size(), from);
        text.resize(n > 0 ? static_cast<size_t>(n) : 0);
    }
    close(fd);
    return text;
}

pid_t readPidFile(const std::string& path) {
    std::string s;
    if (!readFile(path, &s)) return 0;
    long v = 0;
    size_t i = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9' && v < 1000000000L) v = v * 10 + (s[i++] - '0');
    if (i == 0) return 0;
    return static_cast<pid_t>(v);
}

std::string cmdline(pid_t pid, const std::string& procRoot) {
    std::string s;
    if (!readFile(procRoot + "/proc/" + std::to_string(pid) + "/cmdline", &s)) return "";
    for (char& c : s) {
        if (c == '\0') c = ' ';
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

bool processUid(pid_t pid, uid_t* uid, const std::string& procRoot) {
    std::string s;
    if (pid <= 0 || !readFile(procRoot + "/proc/" + std::to_string(pid) + "/status", &s)) return false;
    const size_t at = s.find("\nUid:");
    if (at == std::string::npos) return false;
    size_t i = at + 5;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    size_t j = i;
    while (j < s.size() && s[j] >= '0' && s[j] <= '9') ++j;
    if (j == i || j - i > 10) return false;
    *uid = static_cast<uid_t>(std::stoul(s.substr(i, j - i)));
    return true;
}

int pidfdOpen(pid_t pid) {
    long fd = syscall(SYS_pidfd_open, pid, 0);
    if (fd < 0) return -1;
    fcntl(static_cast<int>(fd), F_SETFD, FD_CLOEXEC);
    return static_cast<int>(fd);
}

}  // namespace session
}  // namespace thimsy
