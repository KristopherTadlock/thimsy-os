// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// /init of test_qemu_update.py's small systems: what a real one does about an update, without anything
// else of it. A start with nothing to do ends the update that is over (settle) and switches off; one on
// trial (thimsy.slot=next) keeps the new system, or falls over like a system that does not start when it
// has no /works. test.do=<what> on the command line, which only the test gives:
//   apply:<file>[:nobackup]   prepare the update /games/<file>, then restart
//   put:<file>:<bytes>        write /dev/vdc's first bytes as /games/<file> (from another disk's system)
//   wipe                      remove Linux/ from the games drive, the update's files and the programs (the same)
// Each line for the test begins with "GUEST " and goes through the kernel's log, which mixes no two lines.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <set>
#include <string>
#include <vector>

namespace {

void say(const char* format, ...) {
    char line[256] = "<4>";
    va_list ap;
    va_start(ap, format);
    vsnprintf(line + 3, sizeof line - 3, format, ap);
    va_end(ap);
    const int fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (fd < 0 || write(fd, line, strlen(line)) < 0) perror(line);
    if (fd >= 0) close(fd);
}

std::string slurp(const char* path) {
    std::string out;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    char buf[4096];
    for (ssize_t n; fd >= 0 && (n = read(fd, buf, sizeof buf)) > 0;) out.append(buf, (size_t)n);
    if (fd >= 0) close(fd);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\0')) out.pop_back();
    return out;
}

std::string word(const std::string& line, const std::string& key) {
    size_t at = (" " + line).find(" " + key + "=");
    if (at == std::string::npos) return "";
    at += key.size() + 1;
    return line.substr(at, line.find(' ', at) - at);
}

[[noreturn]] void leave(int how) {
    umount("/games");
    sync();
    reboot(how);
    for (;;) pause();
}

bool mountGames() {
    const bool ok = mount("/dev/vda6", "/games", "exfat", MS_NOSUID | MS_NODEV | MS_NOATIME, nullptr) == 0;
    if (!ok) say("GUEST no games drive: %s", strerror(errno));
    return ok;
}

int updater(std::vector<std::string> args) {
    args.insert(args.begin(), "/updater");
    for (const std::string& a : {std::string("--no-store"), std::string("--device"), slurp("/device"), std::string("--family"),
                                 std::string("qemu-aarch64-virt"), std::string("--version"), slurp("/version")})
        args.push_back(a);
    std::vector<char*> argv;
    for (std::string& a : args) argv.push_back(&a[0]);
    argv.push_back(nullptr);
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(1, 2);
        execv(argv[0], argv.data());
        _exit(127);
    }
    int st = -1;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

void removeAll(const std::string& path) {
    if (DIR* d = opendir(path.c_str())) {
        while (const struct dirent* e = readdir(d))
            if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) removeAll(path + "/" + e->d_name);
        closedir(d);
    }
    remove(path.c_str());
}

// The programs' files on the games drive, below Linux/opt.
void programs(const std::string& folder, std::set<std::string>* out) {
    DIR* d = opendir(("/games/Linux/opt" + folder).c_str());
    while (const struct dirent* e = d ? readdir(d) : nullptr) {
        if (e->d_name[0] == '.') continue;
        const std::string name = folder + "/" + e->d_name;
        if (e->d_type == DT_DIR) programs(name, out);
        else out->insert(name.substr(1));
    }
    if (d) closedir(d);
}

bool put(const std::string& name, long long left) {
    for (size_t at = name.find('/'); at != std::string::npos; at = name.find('/', at + 1)) mkdir(("/games/" + name.substr(0, at)).c_str(), 0755);
    const int in = open("/dev/vdc", O_RDONLY | O_CLOEXEC);
    const int out = open(("/games/" + name).c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    static char buf[1 << 20];
    while (left > 0) {
        const ssize_t n = read(in, buf, left < (long long)sizeof buf ? (size_t)left : sizeof buf);
        if (n <= 0 || write(out, buf, (size_t)n) != n) return false;
        left -= n;
    }
    return fsync(out) == 0 && close(out) == 0;
}

}  // namespace

int main() {
    mount("dev", "/dev", "devtmpfs", 0, nullptr);
    mount("proc", "/proc", "proc", 0, nullptr);
    mount("sys", "/sys", "sysfs", 0, nullptr);
    mount("run", "/run", "tmpfs", 0, nullptr);
    const std::string line = slurp("/proc/cmdline"), kernel = word(line, "test.kernel"), version = slurp("/version");
    say("GUEST version %s kernel %s", version.c_str(), kernel.c_str());
    std::string what = word(line, "test.do"), arg;
    if (const size_t colon = what.find(':'); colon != std::string::npos) {
        arg = what.substr(colon + 1);
        what.resize(colon);
    }
    if (what == "put" || what == "wipe") {
        const size_t colon = arg.find(':');
        bool ok = mountGames();
        if (ok && what == "put") ok = put(arg.substr(0, colon), atoll(arg.c_str() + colon + 1));
        if (ok && what == "wipe") removeAll("/games/Linux");
        say("GUEST %s %s", what.c_str(), ok ? "ok" : "failed");
        leave(RB_POWER_OFF);
    }
    if (kernel != version) {
        say("GUEST kernel and system are not a pair");
        leave(RB_POWER_OFF);
    }
    const bool trial = word(line, "thimsy.slot") == "next";
    if (trial && access("/works", F_OK) != 0) {
        say("GUEST falls over");
        return 1;   // the kernel panics: its /init is gone
    }
    mkdir("/run/thimsy", 0755);
    if (FILE* f = fopen("/run/thimsy/bootdisk", "w")) {
        fputs("BOOT_DISK=vda\nROOT_PART=vda3\n", f);
        fclose(f);
    }
    mountGames();
    int rc;
    if (what == "apply") {
        const size_t colon = arg.find(':');
        std::vector<std::string> args = {"apply", "/games/" + arg.substr(0, colon)};
        if (colon != std::string::npos) args.push_back("--without-backup");
        rc = updater(args);
    } else {
        rc = updater({trial ? "commit" : "settle"});
    }
    say("GUEST %s %d", what == "apply" ? "apply" : trial ? "commit" : "settle", rc);
    if (what != "apply" && !trial) {
        const bool left = access("/games/Linux/var/update/system.new", F_OK) == 0 ||
                          access("/games/Linux/var/update/system.bak", F_OK) == 0;
        say("GUEST left %s", left ? "something" : "nothing");
        std::set<std::string> files;
        programs("", &files);
        for (const std::string& f : files) say("GUEST program %s", f.c_str());
        leave(RB_POWER_OFF);
    }
    leave(rc == 0 ? RB_AUTOBOOT : RB_POWER_OFF);
}
