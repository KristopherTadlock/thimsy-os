// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The launch cgroups (docs/linux/overlay.md 4.4, decision 11; SESSION-LAUNCH). Every launch gets
//
//     /sys/fs/cgroup/thimsy/launch-<n>/          the launch: cgroup.kill here ends all of it
//                                       stage/   thimsy-stage and the overlay it starts
//                                       game/    the game and every helper it starts
//
// on the cgroup v2 hierarchy. Where the kernel has the memory controller, stage/'s memory.swap.max is 0
// (DECISIONS.md CU-MEMORY): the stage and the Quick Menu are not put into compressed memory nor on the
// card, the game is. That file stays root's. The other files used (cgroup.procs, cgroup.kill,
// cgroup.freeze, cgroup.events) are core files of every non-root cgroup. cgroup.kill needs Linux
// 5.14; the v2 freezer (cgroup.freeze) 5.2. The kernel side is CONFIG_CGROUPS (the v2 freezer and
// cgroup.kill have no option of their own): board/<family>/linux.d/cgroup.fragment.
//
// Delegation: when the launch runs as nano (OA-27's switch, modules/Launch.h), game/ and its
// cgroup.procs, cgroup.threads, cgroup.subtree_control, cgroup.kill, cgroup.freeze and
// cgroup.events are given to nano, so the stage (nano) can freeze and kill its game itself. The
// session puts each process into its cgroup itself, as root, before it drops to nano (joinSelf in the
// child), so nano never needs write access to an ancestor's cgroup.procs.
//
// Fake hardware (--fake-hw, the tests): the tree is plain directories under --root, made with the
// interface files the kernel would provide (cgroup.events reads "populated 0"), and removed with
// their files. Nothing is mounted. The E2E and launch_test drive it.
//
// A helper's own cgroup (SHADER-CUSTOM, modules/ShaderCompile.h): <mount>/thimsy/<name>, beside the
// launches, made for one run with memory.max when the kernel has the memory controller. That needs
// "+memory" in the root's and thimsy/'s cgroup.subtree_control, which the session writes then. memory.swap.max is set to 0 with it, so swap does not
// stretch the limit. Without the controller the helper's caller watches the process's RSS instead.
//
// Not per frame: every call here runs at a launch's start or end, at a sleep or a wake, or on the
// cleanup timer while a launch's processes die.
#pragma once

#include <sys/types.h>

#include <string>
#include <vector>

namespace thimsy {
namespace session {

// cgroup.events: "populated 1\nfrozen 0\n".
struct CgroupEvents {
    bool populated = false;
    bool frozen = false;
};
// False when neither key is in text.
bool parseCgroupEvents(const std::string& text, CgroupEvents* out);

// "launch-<n>" -> n; 0 for any other name.
int launchNumberOf(const std::string& dirName);

class CgroupTree {
 public:
    // mountPoint: root + "/sys/fs/cgroup". fake: --fake-hw (plain directories).
    CgroupTree(std::string mountPoint, bool fake);

    // The hierarchy is cgroup v2 at the mount point; mounts it there when nothing is mounted (Thimsy
    // Base's init mounts no cgroup). mountsFile: root + "/proc/self/mounts". False (with *err) when
    // a cgroup v1 or other filesystem is there, or the mount fails. Fake: makes the directory.
    bool ensureMounted(const std::string& mountsFile, std::string* err);

    const std::string& mountPoint() const { return mount_; }
    // <mount>/thimsy, made when missing.
    std::string base() const { return mount_ + "/thimsy"; }
    bool makeBase(std::string* err);

    std::string launchDir(int n) const;
    std::string stageDir(int n) const { return launchDir(n) + "/stage"; }
    std::string gameDir(int n) const { return launchDir(n) + "/game"; }

    // Makes launch-<n>/{stage,game}. With delegate, gives game/ and its interface files to
    // uid:gid (not under fake). stage/ keeps out of the swap area. False (with *err) when a directory exists already or cannot be made;
    // what was made is removed again.
    bool makeLaunch(int n, bool delegate, uid_t uid, gid_t gid, std::string* err);

    // cgroup.kill: SIGKILL to every process in dir and below (5.14+). Fake: writes "1".
    bool kill(const std::string& dir, std::string* err) const;
    // cgroup.freeze: 1 freezes dir and below, 0 thaws.
    bool freeze(const std::string& dir, bool on, std::string* err) const;
    // cgroup.events of dir; false when unreadable.
    bool events(const std::string& dir, CgroupEvents* out) const;
    // cgroup.procs of dir (this level only); empty when unreadable.
    std::vector<pid_t> procs(const std::string& dir) const;
    // Removes launch-<n> (game/, stage/, then itself). The kernel refuses while a process is in
    // it: false (with *err), and the tree stays. Fake: removes the files too.
    bool removeLaunch(int n, std::string* err) const;
    // The n of every launch-<n> under base(), ascending: left by an earlier session, or still dying.
    std::vector<int> launches() const;

    // <base>/<name>: a cgroup outside the launches (name is not launch-<n>).
    std::string helperDir(const std::string& name) const { return base() + "/" + name; }
    // Makes helperDir(name) (an old one, empty, is removed first) with memory.max = memoryMax bytes
    // when the memory controller is there: *limited says whether it was set. False (with *err) when
    // the directory cannot be made; a controller that cannot be enabled only leaves *limited false.
    // Fake: the controller is there when <mount>/cgroup.controllers names memory; memory.max and
    // memory.events ("oom_kill 0") are made as files.
    bool makeHelper(const std::string& name, unsigned long long memoryMax, bool* limited, std::string* err);
    // memory.events' oom_kill count of dir; -1 when unreadable.
    long oomKills(const std::string& dir) const;
    // rmdir of one cgroup without children (fake: with its files). True when it is gone.
    bool removeDir(const std::string& dir, std::string* err) const;

    // In a forked child before exec, as root: moves the calling process into the cgroup whose
    // cgroup.procs path is given (writes "0"). Async-signal-safe (open, write, close only).
    static bool joinSelf(const char* procsPath);
    // Moves a process into dir from outside, as root (its pid into cgroup.procs). False with errno:
    // ESRCH when it has ended.
    static bool moveIn(const std::string& dir, pid_t pid);

 private:
    // Turns the memory controller on for base()'s children; false when there is none.
    bool memoryBelowBase() const;

    std::string mount_;
    bool fake_;
};

}  // namespace session
}  // namespace thimsy
