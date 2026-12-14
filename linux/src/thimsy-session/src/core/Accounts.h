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

}  // namespace session
}  // namespace thimsy
