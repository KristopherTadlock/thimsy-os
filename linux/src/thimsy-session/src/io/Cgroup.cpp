// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Cgroup.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <sstream>
#include <utility>

#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {
namespace {

// The interface files the kernel makes in every non-root cgroup that this code reads or writes.
// Under fake hardware they are made by hand.
const char* const kInterfaceFiles[] = {"cgroup.procs",  "cgroup.threads", "cgroup.subtree_control",
                                       "cgroup.kill",   "cgroup.freeze",  "cgroup.events"};

std::string errnoText(const char* what) { return std::string(what) + ": " + strerror(errno); }

bool writeText(const std::string& path, const std::string& value, std::string* err) {
    // O_TRUNC as a shell's "echo 1 >" does: kernfs ignores it; a fake tree's file is replaced.
    int fd = open(path.c_str(), O_WRONLY | O_TRUNC | O_CLOEXEC);
    if (fd < 0) {
        if (err) *err = errnoText(("open " + path).c_str());
        return false;
    }
    ssize_t n;
    do {
        n = write(fd, value.data(), value.size());
    } while (n < 0 && errno == EINTR);
    const int e = errno;
    close(fd);
    if (n != static_cast<ssize_t>(value.size())) {
        if (err) *err = "write " + path + ": " + strerror(n < 0 ? e : EIO);
        return false;
    }
    return true;
}

// A fake cgroup's files, as the kernel would show them for an empty, thawed cgroup.
bool makeFakeFiles(const std::string& dir, std::string* err) {
    for (const char* f : kInterfaceFiles) {
        std::string text;
        if (strcmp(f, "cgroup.freeze") == 0) text = "0\n";
        if (strcmp(f, "cgroup.events") == 0) text = "populated 0\nfrozen 0\n";
        AtomicWriteOptions o;
        o.durable = false;
        if (!writeFileAtomic(dir + "/" + f, text, o, err)) return false;
    }
    return true;
}

void removeFakeDir(const std::string& dir) {
    if (DIR* d = opendir(dir.c_str())) {
        while (struct dirent* e = readdir(d)) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            const std::string p = dir + "/" + e->d_name;
            struct stat st;
            if (lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                removeFakeDir(p);
            } else {
                unlink(p.c_str());
            }
        }
        closedir(d);
    }
    rmdir(dir.c_str());
}

}  // namespace

bool parseCgroupEvents(const std::string& text, CgroupEvents* out) {
    std::istringstream in(text);
    std::string key;
    int value = 0;
    bool any = false;
    CgroupEvents ev;
    while (in >> key >> value) {
        if (key == "populated") {
            ev.populated = value != 0;
            any = true;
        } else if (key == "frozen") {
            ev.frozen = value != 0;
            any = true;
        }
    }
    if (any && out) *out = ev;
    return any;
}

int launchNumberOf(const std::string& name) {
    static const std::string kPrefix = "launch-";
    if (name.size() <= kPrefix.size() || name.compare(0, kPrefix.size(), kPrefix) != 0) return 0;
    int n = 0;
    for (size_t i = kPrefix.size(); i < name.size(); ++i) {
        const char c = name[i];
        if (c < '0' || c > '9' || n > 100000000) return 0;
        n = n * 10 + (c - '0');
    }
    return n;
}

CgroupTree::CgroupTree(std::string mountPoint, bool fake) : mount_(std::move(mountPoint)), fake_(fake) {}

bool CgroupTree::ensureMounted(const std::string& mountsFile, std::string* err) {
    if (fake_) {
        if (makeDirs(mount_)) return true;
        if (err) *err = errnoText(("mkdir " + mount_).c_str());
        return false;
    }
    std::string text;
    std::string type;   // the last mount at the point wins (mounts stack)
    if (readFile(mountsFile, &text)) {
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line)) {
            std::istringstream f(line);
            std::string src, point, fsType;
            if (f >> src >> point >> fsType && point == mount_) type = fsType;
        }
    }
    if (type == "cgroup2") return true;
    if (!type.empty()) {
        if (err) *err = mount_ + " holds a " + type + " mount, not cgroup2 (a cgroup v1 layout?)";
        return false;
    }
    if (mount("cgroup2", mount_.c_str(), "cgroup2", MS_NOSUID | MS_NODEV | MS_NOEXEC | MS_RELATIME, nullptr) != 0) {
        if (err) *err = errnoText(("mount cgroup2 on " + mount_).c_str());
        return false;
    }
    return true;
}

bool CgroupTree::makeBase(std::string* err) {
    const std::string b = base();
    struct stat st;
    if (stat(b.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) return true;
    if (mkdir(b.c_str(), 0755) != 0 && errno != EEXIST) {
        if (err) *err = errnoText(("mkdir " + b).c_str());
        return false;
    }
    if (fake_ && !makeFakeFiles(b, err)) return false;
    return true;
}

std::string CgroupTree::launchDir(int n) const { return base() + "/launch-" + std::to_string(n); }

bool CgroupTree::makeLaunch(int n, bool delegate, uid_t uid, gid_t gid, std::string* err) {
    if (!makeBase(err)) return false;
    struct stat st;
    if (stat(launchDir(n).c_str(), &st) == 0) {
        if (err) *err = launchDir(n) + " exists already";
        return false;
    }
    const bool memory = memoryBelowBase();
    const std::string dirs[] = {launchDir(n), stageDir(n), gameDir(n)};
    for (const std::string& d : dirs) {
        if (mkdir(d.c_str(), 0755) != 0) {
            if (err) *err = errnoText(("mkdir " + d).c_str());
            std::string ignored;
            removeLaunch(n, &ignored);
            return false;
        }
        if (fake_ && !makeFakeFiles(d, err)) {
            std::string ignored;
            removeLaunch(n, &ignored);
            return false;
        }
    }
    // The Quick Menu answers at once, however long it was not opened: it stays in memory (CU-MEMORY).
    if (memory && fake_) {
        AtomicWriteOptions o;
        o.durable = false;
        writeFileAtomic(stageDir(n) + "/memory.swap.max", "0", o);
    } else if (memory && writeText(launchDir(n) + "/cgroup.subtree_control", "+memory", nullptr)) {
        writeText(stageDir(n) + "/memory.swap.max", "0", nullptr);   // absent without swap
    }
    if (delegate && !fake_) {
        // Documentation/admin-guide/cgroup-v2.rst, "Delegation": the directory and these files.
        const std::string g = gameDir(n);
        bool ok = chown(g.c_str(), uid, gid) == 0;
        for (const char* f : kInterfaceFiles) ok = ok && chown((g + "/" + f).c_str(), uid, gid) == 0;
        if (!ok) {
            if (err) *err = errnoText(("chown " + g).c_str());
            std::string ignored;
            removeLaunch(n, &ignored);
            return false;
        }
    }
    return true;
}

bool CgroupTree::kill(const std::string& dir, std::string* err) const {
    return writeText(dir + "/cgroup.kill", "1", err);
}

bool CgroupTree::freeze(const std::string& dir, bool on, std::string* err) const {
    if (!writeText(dir + "/cgroup.freeze", on ? "1" : "0", err)) return false;
    if (fake_) {
        // The kernel reports the frozen state in cgroup.events; the fake does it at once.
        CgroupEvents ev;
        events(dir, &ev);
        AtomicWriteOptions o;
        o.durable = false;
        writeFileAtomic(dir + "/cgroup.events",
                        std::string("populated ") + (ev.populated ? "1" : "0") + "\nfrozen " + (on ? "1" : "0") + "\n",
                        o);
    }
    return true;
}

bool CgroupTree::events(const std::string& dir, CgroupEvents* out) const {
    std::string text;
    if (!readFile(dir + "/cgroup.events", &text)) return false;
    return parseCgroupEvents(text, out);
}

std::vector<pid_t> CgroupTree::procs(const std::string& dir) const {
    std::vector<pid_t> out;
    std::string text;
    if (!readFile(dir + "/cgroup.procs", &text)) return out;
    std::istringstream in(text);
    long v = 0;
    while (in >> v) {
        if (v > 0) out.push_back(static_cast<pid_t>(v));
    }
    return out;
}

bool CgroupTree::removeLaunch(int n, std::string* err) const {
    const std::string dirs[] = {gameDir(n), stageDir(n), launchDir(n)};
    if (fake_) {
        removeFakeDir(launchDir(n));
        struct stat st;
        if (stat(launchDir(n).c_str(), &st) == 0) {
            if (err) *err = "cannot remove " + launchDir(n);
            return false;
        }
        return true;
    }
    for (const std::string& d : dirs) {
        if (rmdir(d.c_str()) != 0 && errno != ENOENT) {
            if (err) *err = errnoText(("rmdir " + d).c_str());
            return false;
        }
    }
    return true;
}

std::vector<int> CgroupTree::launches() const {
    std::vector<int> out;
    if (DIR* d = opendir(base().c_str())) {
        while (struct dirent* e = readdir(d)) {
            const int n = launchNumberOf(e->d_name);
            if (n > 0) out.push_back(n);
        }
        closedir(d);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool CgroupTree::memoryBelowBase() const {
    std::string controllers;
    readFile(mount_ + "/cgroup.controllers", &controllers);
    std::istringstream words(controllers);
    std::string w;
    bool memory = false;
    while (words >> w) memory = memory || w == "memory";
    // Either may hold +memory already; a second write of it is accepted.
    return memory && (fake_ || (writeText(mount_ + "/cgroup.subtree_control", "+memory", nullptr) &&
                                writeText(base() + "/cgroup.subtree_control", "+memory", nullptr)));
}

bool CgroupTree::makeHelper(const std::string& name, unsigned long long memoryMax, bool* limited,
                            std::string* err) {
    *limited = false;
    if (name.empty() || name.find('/') != std::string::npos || launchNumberOf(name) > 0) {
        if (err) *err = "bad helper cgroup name " + name;
        return false;
    }
    if (!makeBase(err)) return false;
    const std::string dir = helperDir(name);
    struct stat st;
    if (stat(dir.c_str(), &st) == 0) {
        std::string why;
        if (!removeDir(dir, &why)) {
            if (err) *err = why;
            return false;
        }
    }
    const bool memory = memoryBelowBase();
    if (mkdir(dir.c_str(), 0755) != 0) {
        if (err) *err = errnoText(("mkdir " + dir).c_str());
        return false;
    }
    if (fake_) {
        AtomicWriteOptions o;
        o.durable = false;
        if (!makeFakeFiles(dir, err) || !writeFileAtomic(dir + "/memory.events", "oom_kill 0\n", o, err) ||
            !writeFileAtomic(dir + "/memory.max", "max\n", o, err)) {
            removeFakeDir(dir);
            return false;
        }
    }
    if (memory) {
        *limited = writeText(dir + "/memory.max", std::to_string(memoryMax), nullptr);
        if (!fake_) writeText(dir + "/memory.swap.max", "0", nullptr);   // absent without swap
    }
    return true;
}

long CgroupTree::oomKills(const std::string& dir) const {
    std::string text;
    if (!readFile(dir + "/memory.events", &text)) return -1;
    std::istringstream in(text);
    std::string key;
    long value = 0;
    while (in >> key >> value) {
        if (key == "oom_kill") return value;
    }
    return -1;
}

bool CgroupTree::removeDir(const std::string& dir, std::string* err) const {
    if (fake_) {
        removeFakeDir(dir);
    } else if (rmdir(dir.c_str()) != 0 && errno != ENOENT) {
        if (err) *err = errnoText(("rmdir " + dir).c_str());
        return false;
    }
    struct stat st;
    if (stat(dir.c_str(), &st) == 0) {
        if (err) *err = "cannot remove " + dir;
        return false;
    }
    return true;
}

namespace {

// One write to a cgroup.procs; errno is the write's. Async-signal-safe.
bool writeProcs(const char* procsPath, const char* text, size_t len) {
    const int fd = open(procsPath, O_WRONLY | O_TRUNC | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t n;
    do {
        n = write(fd, text, len);
    } while (n < 0 && errno == EINTR);
    const int e = errno;
    close(fd);
    errno = e;
    return n == static_cast<ssize_t>(len);
}

}  // namespace

bool CgroupTree::joinSelf(const char* procsPath) { return writeProcs(procsPath, "0", 1); }

bool CgroupTree::moveIn(const std::string& dir, pid_t pid) {
    const std::string text = std::to_string(pid);
    return writeProcs((dir + "/cgroup.procs").c_str(), text.data(), text.size());
}

}  // namespace session
}  // namespace thimsy
