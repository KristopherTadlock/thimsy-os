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

#include "thimsy/users.h"

namespace thimsy {
namespace session {

// The user Nano runs as (OA-27, users.table): uid and gid 1000, group "nano".
constexpr uid_t kNanoUid = THIMSY_UID_NANO;
constexpr gid_t kNanoGid = THIMSY_GID_NANO;
constexpr const char* kNanoName = "nano";
// The users of what Nano starts (ROOT-ORDERS-1): games, and Nano's Apps. Never in group nano.
constexpr uid_t kGameUid = THIMSY_UID_GAME;
constexpr gid_t kGameGid = THIMSY_GID_GAME;
constexpr uid_t kAppUid = THIMSY_UID_APP;
constexpr gid_t kAppGid = THIMSY_GID_APP;
// The Syncthing daemon's (ROOT-ORDERS-9): neither Nano's nor a launch's.
constexpr uid_t kSyncthingUid = THIMSY_UID_SYNCTHING;
constexpr gid_t kSyncthingGid = THIMSY_GID_SYNCTHING;
// The group Nano, the games and the apps share.
constexpr gid_t kLibraryGid = THIMSY_GID_LIBRARY;
constexpr const char* kLibraryName = "library";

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
    long long memlockBytes = -1;   // RLIMIT_MEMLOCK: what mlockall may lock; kNoLimit for no limit
    long long coreBytes = -1;      // RLIMIT_CORE: how much of it a crash may leave in a file
};
// A limit's value for "unlimited" (RLIM_INFINITY; io/Privileges.cpp applyLimits).
constexpr long long kNoLimit = 0x7fffffffffffffffLL;
// Nano's (and its scraper's): SCHED_FIFO 80 for the render thread, nice -20, and no limit on locked
// memory. gammaos-nano.rc gives Nano "rlimit memlock" 512 MiB on nano-144, but beside CAP_IPC_LOCK,
// which makes the kernel skip the limit; uid 1000 here has no capability, so the figure itself
// would bind. Nano's mlockall(MCL_CURRENT | MCL_FUTURE) (NanoMenu.cpp; the overlay and the rescue
// screen call it too) is refused with ENOMEM when the process's whole address space, not what it
// has touched, is over the limit (threads' stacks, the GPU driver's and the fonts' mappings count
// in full), and Nano then only logs it and runs unpinned; had it passed, every later mapping over
// the limit would fail instead. No limit is what the capability gave Nano on Android.
constexpr UserLimits kNanoLimits{80, 40, kNoLimit};

// A crash of Nano kept whole (CU-NANO-HEAP): a damaged heap shows only in the memory itself, not in
// the registers the kernel logs. Development images only: their S00devlog sets core_pattern to this,
// in a folder of nano's on the data partition. %E is the program's path: what Nano starts itself (the
// PDF helper, a hook) inherits the limit, and a crash of it must not replace Nano's file. What the
// kernel's core_pattern allows Nano's RLIMIT_CORE to be: where it is this one, kNanoCoreBytes, or half of
// room (what /storage can give, the core that will be replaced included) without kNanoCoreKeeps; else, and
// with too little room for a useful one, -1 (as inherited: none). Half, as the limit is each program's: a
// helper's core and Nano's fit together. A helper's goes at Nano's next start (io/Privileges.h dropOtherCores).
constexpr const char* kNanoCorePattern = "/storage/.nano-core/core.%E";
constexpr const char* kNanoCoreDir = "/storage/.nano-core";
constexpr long long kNanoCoreBytes = 512LL << 20;   // the heaps come first in it, the libraries last
constexpr long long kNanoCoreKeeps = 32LL << 20;    // for settings and logs: the partition has 128 MiB
constexpr long long kNanoCoreLeast = 16LL << 20;
long long nanoCoreBytes(std::string_view corePattern, long long room);
// Nano's core as the kernel names it, for a program at this path.
std::string nanoCoreFile(std::string programPath);

// The supplementary groups of Nano's user: the GPU (video, render), input, sound and the library
// group. Never uinput (padd owns /dev/uinput's pads).
std::vector<std::string> nanoGroupNames();

// The same for a game or an app of this kind (launchIdentity): Nano's, with uinput for a port only
// (OA-45), and never group nano.
std::vector<std::string> launchGroupNames(const std::string& kind);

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

// Which user a launch of this kind runs as (ROOT-ORDERS-1): "retroarch", "standalone" and "port" are
// games, "app" is an app. False for any other kind: such a launch is refused, never started as Nano.
bool launchIdentity(const std::string& kind, uid_t* uid, gid_t* gid);
// That user with its groups and no limits of its own (the launch sets them). Group nano is left out
// even if a caller's accounts name it otherwise: its gid never appears. False for an unknown kind.
bool launchCreds(const Accounts& a, const std::string& kind, UserCreds* out, std::vector<std::string>* missing);

}  // namespace session
}  // namespace thimsy
