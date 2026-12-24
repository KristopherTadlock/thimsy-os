// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Cgroup.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#include <sstream>
#include <utility>

#include "thimsy/atomic_file.h"

namespace thimsy {
namespace stage {

std::string gameCgroupFromSelf(const std::string& procSelfCgroup, const std::string& mount) {
    std::istringstream in(procSelfCgroup);
    std::string line;
    while (std::getline(in, line)) {
        // cgroup v2's line is "0::<path>"; v1 hierarchies have a non-zero id and a controller list.
        if (line.compare(0, 3, "0::") != 0) continue;
        std::string path = line.substr(3);
        while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
        const std::string leaf = "/stage";
        if (path.size() <= leaf.size() || path.compare(path.size() - leaf.size(), leaf.size(), leaf) != 0)
            return {};
        return mount + path.substr(0, path.size() - leaf.size()) + "/game";
    }
    return {};
}

bool parseCgroupEvents(const std::string& text, bool* populated, bool* frozen) {
    std::istringstream in(text);
    std::string key;
    int value = 0;
    bool havePop = false;
    bool haveFrozen = false;
    while (in >> key >> value) {
        if (key == "populated") {
            *populated = value != 0;
            havePop = true;
        } else if (key == "frozen") {
            *frozen = value != 0;
            haveFrozen = true;
        }
    }
    return havePop && haveFrozen;
}

int64_t parseCpuStat(const std::string& text) {
    std::istringstream in(text);
    std::string key;
    int64_t value = 0;
    while (in >> key >> value) {
        if (key == "usage_usec") return value < 0 ? -1 : value;
    }
    return -1;
}

Cgroup::~Cgroup() {
    if (inotifyFd_ >= 0) ::close(inotifyFd_);
}

bool Cgroup::present() const {
    if (dir_.empty()) return false;
    struct stat st;
    return stat((dir_ + "/cgroup.events").c_str(), &st) == 0;
}

bool Cgroup::events(bool* populated, bool* frozen) const {
    std::string text;
    if (dir_.empty() || !readFile(dir_ + "/cgroup.events", &text)) return false;
    return parseCgroupEvents(text, populated, frozen);
}

int64_t Cgroup::cpuUsec() const {
    std::string text;
    if (dir_.empty() || !readFile(dir_ + "/cpu.stat", &text)) return -1;
    return parseCpuStat(text);
}

bool Cgroup::writeFile(const char* name, const char* value, std::string* err) {
    const std::string path = dir_ + "/" + name;
    // cgroupfs files take one write; no truncation or temp file (O_TRUNC is harmless on a plain
    // test file and ignored by cgroupfs).
    int fd = open(path.c_str(), O_WRONLY | O_CLOEXEC | O_TRUNC);
    if (fd < 0) {
        if (err) *err = path + ": " + strerror(errno);
        return false;
    }
    const size_t len = strlen(value);
    ssize_t n = write(fd, value, len);
    const int e = errno;
    ::close(fd);
    if (n != static_cast<ssize_t>(len)) {
        if (err) *err = path + ": " + (n < 0 ? strerror(e) : "short write");
        return false;
    }
    return true;
}

bool Cgroup::freeze(bool on, std::string* err) { return writeFile("cgroup.freeze", on ? "1" : "0", err); }

bool Cgroup::kill(std::string* err) { return writeFile("cgroup.kill", "1", err); }

int Cgroup::watch(std::string* err) {
    if (inotifyFd_ >= 0) return inotifyFd_;
    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0) {
        if (err) *err = std::string("inotify: ") + strerror(errno);
        return -1;
    }
    const std::string path = dir_ + "/cgroup.events";
    if (inotify_add_watch(fd, path.c_str(), IN_MODIFY | IN_CLOSE_WRITE) < 0) {
        if (err) *err = path + ": " + strerror(errno);
        ::close(fd);
        return -1;
    }
    inotifyFd_ = fd;
    return fd;
}

void Cgroup::drainWatch() {
    if (inotifyFd_ < 0) return;
    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    while (read(inotifyFd_, buf, sizeof buf) > 0) {
    }
}

}  // namespace stage
}  // namespace thimsy
