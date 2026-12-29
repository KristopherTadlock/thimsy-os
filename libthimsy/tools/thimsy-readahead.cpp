// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-readahead: a start's files are read from the card before they are asked for (BOOT-1500, step 4).
//
//   thimsy-readahead [--root DIR] [--until FILE] [--limit SECONDS] [--report DIR] LIST
//   thimsy-readahead --run [--root DIR] WANTED PROGRAM [ARGUMENT ...]
//
// The first form reads what LIST names into the kernel's page cache, in LIST's order, so that Nano and
// its libraries find their pages in memory. It gives way to the rest of the start: its own work runs at
// the lowest CPU priority (SCHED_IDLE), its requests ask for the idle I/O class, and it has one request of
// at most 1 MiB on its way at any moment. Unpacking what it reads is not at that priority: EROFS does
// that in the kernel, mostly in a worker of high priority, while this waits. S00base starts it as the
// start's first action, before any mount, and nothing ever waits for it: a missing list, a file that has
// gone or changed, or no program at all only means that the start is as slow as without it.
//
// SCHED_IDLE is not enough by itself: the kernel shares a core between sessions first
// (CONFIG_SCHED_AUTOGROUP), and Nano has one of its own, so a lone idle program in another one would get
// that session's full share. So this makes itself a session too and gives it the least weight there is
// (thimsy/session_weight.h), as soon as /proc is mounted.
//
// It ends when the list does, when FILE of --until starts with "1" (the menu is on the screen), at the
// first read error (a failing card: its retries would hold up Nano's own reads), or after --limit seconds
// (30 unless given; a read the card is still busy with is not cut short). LIST is made with the image (linux/board/common/post-image.d/lib/readahead_list.py). Its
// lines:
//   OFFSET LENGTH PATH   that part of the file; LENGTH 0 is up to its end
//   dir MAX PATH         every regular file in the folder and two folders below it, MAX bytes in all
//   wait PATH            go on when PATH exists (/storage is mounted later than this starts)
//   # ...                nothing
// Only regular files are read, and a name that is a link is not followed: the folders under /storage are
// Nano's user's, and this runs as root. Nothing that is read goes anywhere but the page cache.
// --root puts DIR before every path (the tests). --report writes readahead-start and readahead-done
// (seconds since the kernel's start, as lib.sh's thimsy_mark does) and readahead.txt into DIR when done,
// if DIR exists.
//
// The second form runs PROGRAM at the same low priorities, for work the start does beside Nano's
// (D12drivers' modules), until the file WANTED is there: from then on something waits for PROGRAM,
// and it has the usual priorities, so that a busy game cannot starve it. It exits as PROGRAM does (128 and
// the signal's number when one ended it), 127 when PROGRAM cannot be started. WANTED "-": nothing waits for
// PROGRAM, and it keeps the low priorities to its end (D61ports' copy).
//
// C's library alone, linked without C++'s: this has to be on its way before it reads what others need.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "thimsy/session_weight.h"

namespace {

constexpr size_t kBuffer = 64 * 1024;
constexpr int kBuffers = 16;           // of them in one request: 1 MiB
constexpr long kWaitStepNs = 20000000;
constexpr int kDirDepth = 2;
constexpr int kIoIdle = 3 << 13;       // linux/ioprio.h: IOPRIO_PRIO_VALUE(IOPRIO_CLASS_IDLE, 0)
constexpr long kWantedStepNs = 50000000;
constexpr const char* kReadError = "a read error";

struct State {
    const char* root = "";
    const char* until = nullptr;
    double deadline = 0;
    bool grouped = false;              // the session's weight is set, or there is none to set
    long files = 0, missing = 0;
    unsigned long long bytes = 0;
    const char* ended = nullptr;       // why it stopped before the list's end
};

char gBuffer[kBuffer];

double secondsUp() {
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_nsec) / 1e9;
}

// pid 0: this process.
void setPriorities(pid_t pid, bool idle) {
    struct sched_param p;
    memset(&p, 0, sizeof p);
    sched_setscheduler(pid, idle ? SCHED_IDLE : SCHED_OTHER, &p);
    syscall(SYS_ioprio_set, 1 /* IOPRIO_WHO_PROCESS */, pid, idle ? kIoIdle : 0);
}

// A session of its own. False: this stays in its parent's, whose weight is not this program's to change.
bool ownSession() {
    return setsid() != -1 || getsid(0) == getpid();
}

// This process's session gets the least weight. True when there is nothing more to do: it is set, or this
// kernel has no such groups. False while /proc is not mounted.
bool weighSession(const char* root) {
    if (thimsy::setSessionNice(root, "self", thimsy::kLeastSessionNice)) return true;
    char path[4096];
    const int n = snprintf(path, sizeof path, "%s/proc/self", root);
    // There, but refused or without the file: the priorities are what is left.
    return n <= 0 || static_cast<size_t>(n) >= sizeof path || access(path, F_OK) == 0;
}

bool over(State& s) {
    if (!s.grouped) s.grouped = weighSession(s.root);
    if (s.ended) return true;
    if (secondsUp() >= s.deadline) {
        s.ended = "the time was up";
        return true;
    }
    if (!s.until) return false;
    const int fd = open(s.until, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    char c = 0;
    if (read(fd, &c, 1) == 1 && c == '1') s.ended = "the menu is on the screen";
    close(fd);
    return s.ended != nullptr;
}

// root + path in out; false when it does not fit.
bool place(const State& s, const char* path, char* out, size_t size) {
    const int n = snprintf(out, size, "%s%s", s.root, path);
    return n > 0 && static_cast<size_t>(n) < size;
}

// length 0: up to the end. Returns the bytes read.
unsigned long long readPart(State& s, int at, const char* path, unsigned long long offset,
                            unsigned long long length) {
    const int fd = openat(at, path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    struct stat st;
    if (fd < 0 && (errno == EIO || errno == EUCLEAN)) s.ended = kReadError;
    if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        if (fd >= 0) close(fd);
        ++s.missing;
        return 0;
    }
    ++s.files;
    // The kernel then reads what is asked for in one piece and nothing beyond it.
    posix_fadvise(fd, 0, 0, POSIX_FADV_RANDOM);
    unsigned long long done = 0;
    while (length == 0 || done < length) {
        if (done != 0 && over(s)) break;
        // One request, and every part of it into the same buffer: nobody looks at what was read, and a
        // small buffer stays in the CPU's cache.
        struct iovec parts[kBuffers];
        int count = 0;
        for (size_t asked = 0; count < kBuffers && (length == 0 || done + asked < length); asked += kBuffer) {
            const unsigned long long left = length == 0 ? kBuffer : length - done - asked;
            parts[count].iov_base = gBuffer;
            parts[count++].iov_len = left < kBuffer ? static_cast<size_t>(left) : kBuffer;
        }
        const ssize_t n = preadv(fd, parts, count, static_cast<off_t>(offset + done));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) s.ended = kReadError;
        if (n <= 0) break;
        done += static_cast<unsigned long long>(n);
    }
    close(fd);
    s.bytes += done;
    return done;
}

// Reads the folder's files, up to left bytes in all; returns what is left of them.
unsigned long long readFolder(State& s, int at, const char* path, int depth, unsigned long long left) {
    const int fd = openat(at, path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    DIR* d = fd >= 0 ? fdopendir(fd) : nullptr;
    if (!d) {
        if (fd >= 0) close(fd);
        if (depth == kDirDepth) ++s.missing;
        return left;
    }
    while (struct dirent* e = readdir(d)) {
        if (left == 0 || over(s)) break;
        if (e->d_name[0] == '.') continue;
        struct stat st;
        if (fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth > 0) left = readFolder(s, fd, e->d_name, depth - 1, left);
        } else if (S_ISREG(st.st_mode) && st.st_size > 0) {
            left -= readPart(s, fd, e->d_name, 0, left);
        }
    }
    closedir(d);
    return left;
}

void waitFor(State& s, const char* path) {
    const struct timespec step = {0, kWaitStepNs};
    while (access(path, F_OK) != 0 && !over(s)) nanosleep(&step, nullptr);
}

// A number with a space after it; *text moves behind both.
bool number(char** text, unsigned long long* out) {
    char* end = nullptr;
    if (**text < '0' || **text > '9') return false;
    errno = 0;
    *out = strtoull(*text, &end, 10);
    if (errno != 0 || *end != ' ') return false;
    *text = end + 1;
    return true;
}

void line(State& s, char* text) {
    char path[4096];
    unsigned long long a = 0, b = 0;
    if (strncmp(text, "wait ", 5) == 0) {
        if (place(s, text + 5, path, sizeof path)) waitFor(s, path);
    } else if (strncmp(text, "dir ", 4) == 0) {
        text += 4;
        if (number(&text, &a) && place(s, text, path, sizeof path)) readFolder(s, AT_FDCWD, path, kDirDepth, a);
    } else if (number(&text, &a) && number(&text, &b) && place(s, text, path, sizeof path)) {
        readPart(s, AT_FDCWD, path, a, b);
    }
}

void report(const State& s, const char* dir, double start) {
    const double end = secondsUp();
    const char* names[] = {"readahead-start", "readahead-done", "readahead.txt"};
    for (int i = 0; i < 3; ++i) {
        char path[4096];
        const int n = snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        if (n <= 0 || static_cast<size_t>(n) >= sizeof path) return;
        const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
        if (fd < 0) return;
        if (i < 2) {
            dprintf(fd, "%.2f\n", i == 0 ? start : end);
        } else {
            dprintf(fd, "%.2f to %.2f: %llu KiB read, %ld parts, %ld missing; %s\n", start, end, s.bytes / 1024,
                    s.files, s.missing, s.ended ? s.ended : "the whole list");
        }
        close(fd);
    }
}

int usage() {
    fputs("usage: thimsy-readahead [--root DIR] [--until FILE] [--limit SECONDS] [--report DIR] LIST\n"
          "       thimsy-readahead --run [--root DIR] WANTED PROGRAM [ARGUMENT ...]\n", stderr);
    return 64;
}

int become(char** argv) {
    execvp(argv[0], argv);
    fprintf(stderr, "thimsy-readahead: %s: %s\n", argv[0], strerror(errno));
    return 127;
}

// The program is lowered before it starts and raised by this process, which keeps the usual priority: a
// starved program could not raise itself. It stops itself once it has its own session, so that nothing it
// still does on its own can undo a raise.
int run(const char* root, const char* wanted, char** argv) {
    if (strcmp(wanted, "-") == 0) {   // nothing ever waits for it, so nobody has to raise it
        if (ownSession()) weighSession(root);
        setPriorities(0, true);
        return become(argv);
    }
    if (access(wanted, F_OK) == 0) return become(argv);
    signal(SIGCHLD, SIG_DFL);   // ignored, there would be no exit status
    sigset_t child, before;
    sigemptyset(&child);
    sigaddset(&child, SIGCHLD);
    sigprocmask(SIG_BLOCK, &child, &before);   // for sigtimedwait below
    const pid_t pid = fork();
    if (pid <= 0) {
        if (pid == 0) {
            if (ownSession()) weighSession(root);
            raise(SIGSTOP);
        }
        sigprocmask(SIG_SETMASK, &before, nullptr);
        return become(argv);   // no second process: as without this program
    }
    int status = 0;
    pid_t r;
    while ((r = waitpid(pid, &status, WUNTRACED)) < 0 && errno == EINTR) {}
    if (r == pid && WIFSTOPPED(status)) {
        setPriorities(pid, true);
        kill(pid, SIGCONT);
        const struct timespec step = {0, kWantedStepNs};
        while ((r = waitpid(pid, &status, WNOHANG)) == 0 && access(wanted, F_OK) != 0)
            sigtimedwait(&child, nullptr, &step);
        if (r == 0) {
            char number[16];
            snprintf(number, sizeof number, "%d", static_cast<int>(pid));
            thimsy::setSessionNice(root, number, 0);
            setPriorities(pid, false);
            while ((r = waitpid(pid, &status, 0)) < 0 && errno == EINTR) {}
        }
    }
    if (r != pid) return 127;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "--run") == 0) {
        const bool rooted = argc > 3 && strcmp(argv[2], "--root") == 0;
        const int at = rooted ? 4 : 2;
        if (argc < at + 2) return usage();
        return run(rooted ? argv[3] : "", argv[at], argv + at + 1);
    }
    State s;
    const char* reportDir = nullptr;
    long limit = 30;
    int i = 1;
    for (; i + 1 < argc && argv[i][0] == '-'; i += 2) {
        const char* value = argv[i + 1];
        if (strcmp(argv[i], "--root") == 0) {
            s.root = value;
        } else if (strcmp(argv[i], "--until") == 0) {
            s.until = value;
        } else if (strcmp(argv[i], "--report") == 0) {
            reportDir = value;
        } else if (strcmp(argv[i], "--limit") == 0) {
            char* end = nullptr;
            limit = strtol(value, &end, 10);
            if (!*value || *end || limit < 0 || limit > 3600) return usage();
        } else {
            return usage();
        }
    }
    if (argc - i != 1 || argv[i][0] == '\0' || argv[i][0] == '-') return usage();
    const double start = secondsUp();
    s.deadline = start + static_cast<double>(limit);
    setPriorities(0, true);
    s.grouped = !ownSession();
    FILE* list = fopen(argv[i], "re");
    if (!list) return 0;   // no list: the start goes on as it did without one
    char* text = nullptr;
    size_t size = 0;
    ssize_t n;
    while (!over(s) && (n = getline(&text, &size, list)) > 0) {
        if (text[n - 1] == '\n') text[n - 1] = '\0';
        if (text[0] != '#' && text[0] != '\0') line(s, text);
    }
    free(text);
    fclose(list);
    if (reportDir) report(s, reportDir, start);
    return 0;
}
