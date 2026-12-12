// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// /etc/passwd and /etc/group, read without libc's NSS (the root's files are Buildroot's
// makeusers output, linux/board/common/users.table). The launcher uses the groups for a game's
// supplementary groups (modules/Launch.h), the node policy for its owners (core/NodePolicy.h).
#pragma once

#include <sys/types.h>

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace thimsy {
namespace session {

// The user Nano runs as (OA-27, users.table): uid and gid 1000, group "nano".
constexpr uid_t kNanoUid = 1000;
constexpr gid_t kNanoGid = 1000;
constexpr const char* kNanoName = "nano";

constexpr const char* kPasswdFile = "/etc/passwd";
constexpr const char* kGroupFile = "/etc/group";

// /etc/group: name -> gid. Comments, short lines and non-numeric ids are skipped.
std::map<std::string, gid_t> parseGroupFile(std::string_view text);
// /etc/passwd: name -> uid, the same way.
std::map<std::string, uid_t> parsePasswdFile(std::string_view text);

// Both files of a root, read once.
struct Accounts {
    std::map<std::string, uid_t> users;
    std::map<std::string, gid_t> groups;
    // A user or group by name or by number ("0", "1000"); false when it is neither.
    bool uid(const std::string& nameOrId, uid_t* out) const;
    bool gid(const std::string& nameOrId, gid_t* out) const;
};
// Reads <root>/etc/passwd and <root>/etc/group (root "" for the real one). A missing file leaves its
// map empty: numbers still resolve.
Accounts readAccounts(const std::string& root);

// ---- Who a process the session starts becomes (OA-27, nonroot_nano_plan.md 4.2; W40-D14c) ------

// Rlimits in place of capabilities. Negative: left as inherited.
struct UserLimits {
    int rtprio = -1;               // RLIMIT_RTPRIO: SCHED_FIFO up to this priority
    int nice = -1;                 // RLIMIT_NICE: nice down to 20 - nice
    long long memlockBytes = -1;   // RLIMIT_MEMLOCK: what mlockall may lock
};
// Nano's (and its scraper's): SCHED_FIFO 80 for the render thread, nice -20, mlockall's 512 MiB
// (gammaos-nano.rc's rlimit memlock, the Android figure).
constexpr UserLimits kNanoLimits{80, 40, 512LL * 1024 * 1024};

// The supplementary groups of Nano's user: the GPU (video, render), input and sound. A port's game
// adds uinput (OA-45); the stage and Nano never have it (padd owns /dev/uinput's pads).
std::vector<std::string> nanoGroupNames(bool withUinput = false);

// A user, its groups and its limits.
struct UserCreds {
    uid_t uid = 0;
    gid_t gid = 0;
    std::vector<gid_t> groups;
    UserLimits limits;
};
// Nano's user with the named groups, from the accounts; a name /etc/group lacks is left out and
// added to *missing (the caller logs it: the process starts without that group).
UserCreds nanoCreds(const Accounts& a, const std::vector<std::string>& groupNames, const UserLimits& limits,
                    std::vector<std::string>* missing);

}  // namespace session
}  // namespace thimsy
