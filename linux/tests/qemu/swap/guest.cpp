// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The programs of the swap file's guest test (swap_guest.py; DECISIONS.md CU-MEMORY):
//   fill MB DIR     takes that much memory, half of each page noise and half known text, then waits for
//                   files in DIR: "check" (reads all of it: the answer is in "checked"), "half" (gives
//                   half back), "end"
//   try PATH UID    what a user can do with the folder at PATH and its file
//   view FROM AT DIR   a launch's view of the drive (io/LaunchViews.h), kept until DIR/end; for each
//                   DIR/go it writes to DIR/seen what a game sees there, and one with a user
//                   namespace of its own that tries to take the cover off
//   bind FROM AT    a USB slot's view (bindFollowing)
//   attrs PATH      exFAT's attributes
//   watch SECONDS   every so often, the free memory and where each program waits
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <functional>
#include <string>

#include "io/LaunchViews.h"

using namespace thimsy::session;

namespace {

constexpr size_t kPage = 4096;
const char kKnown[] = "THIMSY-KNOWN-TEXT-";   // what the search of the raw card looks for

bool there(const std::string& p) { return access(p.c_str(), F_OK) == 0; }
void say(const std::string& path, const std::string& text) {
    const std::string part = path + ".new";
    FILE* f = fopen(part.c_str(), "w");
    if (!f) return;
    fputs(text.c_str(), f);
    fclose(f);
    rename(part.c_str(), path.c_str());
}

uint64_t next(uint64_t* s) {
    *s ^= *s << 13;
    *s ^= *s >> 7;
    *s ^= *s << 17;
    return *s;
}
void page(uint64_t n, unsigned char* out) {
    uint64_t s = n * 0x9E3779B97F4A7C15ull + 1;
    for (size_t i = 0; i < kPage / 2; i += 8) {
        const uint64_t v = next(&s);
        memcpy(out + i, &v, 8);
    }
    char line[40];
    snprintf(line, sizeof line, "%s%014llu", kKnown, static_cast<unsigned long long>(n));
    for (size_t i = kPage / 2; i < kPage; i += 32) memcpy(out + i, line, 32);
}

int fill(size_t mb, const std::string& dir) {
    size_t pages = mb * 256;
    unsigned char* m = static_cast<unsigned char*>(
        mmap(nullptr, pages * kPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    if (m == MAP_FAILED) return 1;
    for (size_t i = 0; i < pages; ++i) page(i, m + i * kPage);
    say(dir + "/ready", "yes\n");
    size_t from = 0;
    for (;;) {
        if (there(dir + "/check")) {
            unlink((dir + "/check").c_str());
            size_t bad = 0;
            unsigned char want[kPage];
            for (size_t i = from; i < pages; ++i) {
                page(i, want);
                bad += memcmp(want, m + i * kPage, kPage) != 0;
            }
            say(dir + "/checked", bad == 0 ? "good\n" : "bad " + std::to_string(bad) + "\n");
        }
        if (there(dir + "/half")) {
            unlink((dir + "/half").c_str());
            munmap(m, pages / 2 * kPage);
            from = pages / 2;
            say(dir + "/halved", "yes\n");
        }
        if (there(dir + "/end")) return 0;
        usleep(100000);
    }
}

std::string result(const char* what, bool ok) { return std::string(what) + (ok ? "=YES " : "=no "); }

std::string attempt(const std::string& path) {
    std::string out;
    const std::string file = path + "/pages";
    FILE* ls = popen(("ls -a '" + path + "' 2>/dev/null | grep -v '^\\.\\.*$' | wc -l").c_str(), "r");
    int names = -1;
    if (ls) {
        if (fscanf(ls, "%d", &names) != 1) names = -1;
        pclose(ls);
    }
    out += result("list", names > 0);
    int fd = open(file.c_str(), O_RDONLY);
    out += result("read", fd >= 0);
    if (fd >= 0) close(fd);
    fd = open(file.c_str(), O_WRONLY);
    out += result("write", fd >= 0);
    if (fd >= 0) close(fd);
    fd = open((path + "/mine").c_str(), O_WRONLY | O_CREAT, 0600);
    out += result("make", fd >= 0);
    if (fd >= 0) close(fd);
    out += result("rename", rename(path.c_str(), (path + "-2").c_str()) == 0);
    out += result("delete", unlink(file.c_str()) == 0);
    out += result("rmdir", rmdir(path.c_str()) == 0);
    for (const char* d : {"/dev/zram0", "/dev/loop0", "/dev/dm-0", "/dev/dm-1", "/dev/mapper/control", "/dev/vda"}) {
        fd = open(d, O_RDONLY);
        if (fd >= 0) {
            out += std::string("device") + d + "=YES ";
            close(fd);
        }
    }
    return out + "\n";
}

// f in a child of its own as uid; its answer through a pipe.
std::string asUser(int uid, const std::function<std::string()>& f) {
    int p[2];
    if (pipe(p) != 0) return "no pipe\n";
    const pid_t child = fork();
    if (child == 0) {
        close(p[0]);
        if (setgid(static_cast<gid_t>(uid)) != 0 || setuid(static_cast<uid_t>(uid)) != 0) _exit(1);
        const std::string s = f();
        if (write(p[1], s.data(), s.size()) < 0) _exit(1);
        _exit(0);
    }
    close(p[1]);
    std::string out;
    char buf[512];
    for (ssize_t n; (n = read(p[0], buf, sizeof buf)) > 0;) out.append(buf, static_cast<size_t>(n));
    close(p[0]);
    waitpid(child, nullptr, 0);
    return out.empty() ? "no answer\n" : out;
}

// A game may make a user namespace, be root in it and have mounts of its own.
std::string fromInside(const std::string& path) {
    const unsigned uid = getuid();
    if (unshare(CLONE_NEWUSER | CLONE_NEWNS) != 0) return std::string("no namespace: ") + strerror(errno) + "\n";
    const int fd = open("/proc/self/uid_map", O_WRONLY);
    dprintf(fd, "0 %u 1", uid);
    close(fd);
    std::string out = result("umount", umount2(path.c_str(), 0) == 0);
    out += result("detach", umount2(path.c_str(), MNT_DETACH) == 0);
    const std::string drive = path.substr(0, path.rfind('/'));
    mkdir("/tmp/again", 0700);
    out += result("bind-without", mount(drive.c_str(), "/tmp/again", nullptr, MS_BIND, nullptr) == 0);
    return out + attempt(path);
}

std::string whole(const std::string& path) {
    std::string out;
    char buf[2048];
    const int fd = open(path.c_str(), O_RDONLY);
    for (ssize_t n; fd >= 0 && (n = read(fd, buf, sizeof buf)) > 0;) out.append(buf, static_cast<size_t>(n));
    if (fd >= 0) close(fd);
    return out;
}

// Not zram's own statistics: they wait until a write to the card is over.
int watch(int seconds) {
    mlockall(MCL_CURRENT | MCL_FUTURE);
    for (;;) {
        std::string out = "WATCH " + whole("/proc/uptime") + whole("/proc/meminfo").substr(0, 84) +
                          whole("/proc/pressure/memory") + whole("/proc/pressure/io") + whole("/sys/block/vda/stat");
        DIR* d = opendir("/proc");
        for (dirent* e = d ? readdir(d) : nullptr; e; e = readdir(d)) {
            const std::string p = std::string("/proc/") + e->d_name;
            if (e->d_name[0] < '1' || e->d_name[0] > '9' || atoi(e->d_name) == getpid()) continue;
            std::string s = whole(p + "/stat");
            const size_t end = s.rfind(')');
            if (end == std::string::npos || s.size() < end + 3) continue;
            const char state = s[end + 2];
            const bool kernel = whole(p + "/cmdline").empty();
            if (state == 'Z' || (kernel && (state == 'S' || state == 'I'))) continue;
            out += s.substr(0, end + 3) + "\n" + whole(p + "/stack");
        }
        if (d) closedir(d);
        if (write(1, out.data(), out.size()) < 0) return 1;
        sleep(static_cast<unsigned>(seconds));
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::string verb = argc > 1 ? argv[1] : "";
    if (verb == "fill" && argc == 4) return fill(static_cast<size_t>(atoi(argv[2])), argv[3]);
    if (verb == "watch" && argc == 3) return watch(atoi(argv[2]));
    if (verb == "try" && argc == 4) {
        const std::string path = argv[2];
        fputs(asUser(atoi(argv[3]), [&] { return attempt(path); }).c_str(), stdout);
        return 0;
    }
    if (verb == "bind" && argc == 4) {
        const int e = bindFollowing(realViewSys(), argv[2], argv[3], MS_NOSUID | MS_NODEV | MS_NOEXEC);
        printf("%s\n", e == 0 ? "ok" : strerror(e));
        return e != 0;
    }
    if (verb == "attrs" && argc == 3) {
        const int fd = open(argv[2], O_RDONLY);
        uint32_t a = 0;
        const int e = fd < 0 || ioctl(fd, _IOR('r', 0x10, uint32_t), &a) != 0 ? errno : 0;
        printf("%s\n", e != 0 ? strerror(e) : (a & 6) == 6 ? "hidden system" : "plain");
        return e != 0;
    }
    if (verb == "view" && argc == 5) {
        // As the session does it: the copy is made before, attached in the child's own namespace.
        const std::string from = argv[2], at = argv[3], dir = argv[4];
        ViewSys& sys = realViewSys();
        int folder = -1, tree = -1;
        int e = sys.openFolder(from, &folder);
        if (e == 0) e = sys.cloneTree(folder, true, &tree);
        if (e == 0) e = sys.setTree(tree, -1, MS_NOSUID | MS_NODEV | MS_NOEXEC, true);
        if (folder >= 0) sys.closeFd(folder);
        if (e == 0) e = sys.newNamespace();
        if (e == 0) e = sys.detach(at);
        if (e == 0) e = sys.attach(tree, at);
        if (tree >= 0) sys.closeFd(tree);
        say(dir + "/view", e == 0 ? "ok\n" : std::string("failed: ") + strerror(e) + "\n");
        const std::string path = at + "/.thimsy-swap";
        while (e == 0 && !there(dir + "/end")) {
            if (there(dir + "/go")) {
                unlink((dir + "/go").c_str());
                std::string s = "game: " + asUser(10001, [&] { return attempt(path); });
                s += "inside: " + asUser(10001, [&] { return fromInside(path); });
                say(dir + "/seen", s);
            }
            usleep(100000);
        }
        return e != 0;
    }
    fprintf(stderr, "guest: unknown command\n");
    return 2;
}
