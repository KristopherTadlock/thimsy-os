// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The game's cgroup v2 directory, which the session made and delegated to nano (docs/linux/
// overlay.md 4.4: /sys/fs/cgroup/thimsy/launch-<n>/game, its cgroup.procs, cgroup.kill,
// cgroup.freeze and cgroup.events chowned to nano). The stage runs in the sibling `stage`
// directory, so it finds the game's from /proc/self/cgroup.
//
// cgroup.events changes are watched with inotify (the kernel sends a modify event on a value
// change, Documentation/admin-guide/cgroup-v2.rst), so nothing polls. The same code runs on a fake
// tree of plain files in tests: a test writes "populated 0" itself when it has killed its fake game.
#pragma once

#include <cstdint>
#include <string>
#include <utility>

namespace thimsy {
namespace stage {

// The game's cgroup directory from /proc/self/cgroup's text ("0::/thimsy/launch-3/stage" ->
// "<mount>/thimsy/launch-3/game"); "" when the stage is not in a `stage` cgroup of v2.
std::string gameCgroupFromSelf(const std::string& procSelfCgroup, const std::string& mount = "/sys/fs/cgroup");

// cpu.stat's text: the processor time used, in microseconds (its usage_usec line, which every cgroup v2
// directory but the root has with or without the cpu controller); -1 when it is not there.
int64_t parseCpuStat(const std::string& text);

// cgroup.events' text: "populated 0|1" and "frozen 0|1" lines. False when a field is missing.
bool parseCgroupEvents(const std::string& text, bool* populated, bool* frozen);

class Cgroup {
 public:
    explicit Cgroup(std::string dir) : dir_(std::move(dir)) {}
    ~Cgroup();
    Cgroup(const Cgroup&) = delete;
    Cgroup& operator=(const Cgroup&) = delete;

    const std::string& dir() const { return dir_; }
    // cgroup.events exists.
    bool present() const;
    // Reads cgroup.events. False when it cannot be read or parsed.
    bool events(bool* populated, bool* frozen) const;
    // The processor time every process of it, ended ones too, has used (cpu.stat); -1 when it cannot be read.
    int64_t cpuUsec() const;
    bool freeze(bool on, std::string* err);
    // "1" into cgroup.kill: SIGKILL to every process in it and below (Linux 5.14).
    bool kill(std::string* err);

    // An inotify fd watching cgroup.events (non-blocking, close-on-exec); -1 on failure. Owned.
    int watch(std::string* err);
    // Reads and drops the pending inotify events.
    void drainWatch();

 private:
    bool writeFile(const char* name, const char* value, std::string* err);

    std::string dir_;
    int inotifyFd_ = -1;
};

}  // namespace stage
}  // namespace thimsy
