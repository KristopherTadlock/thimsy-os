// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Dropping root in a child the session starts (SpawnSpec::preExec), for the helpers that run with
// Nano's rights and no more: Syncthing (modules/Syncthing.h) and the shader compiler
// (modules/ShaderCompile.h). Two forms, as Nano runs today (OA-27's switch, Session.cpp's
// kNanoRunsAsNano):
//
//   asNano   setgroups(0), then setresgid and setresuid to uid:gid: an ordinary user;
//   else     uid 0 with every capability gone, the bounding set included, and SECBIT_NOROOT locked,
//            so an exec gains none back. It still owns root's files, which is why each caller hides
//            or leaves read-only what it must not reach.
//
// Both end with no_new_privs, so a set-uid program cannot raise it again.
//
// Nano itself and its scraper (W40-D14c, nonroot_nano_plan.md 4.2) take dropToUser: their rlimits
// first (while still root, which may raise a hard limit), then the groups, gid and uid, checked,
// then no_new_privs. The launcher's stage and game take it too (modules/Launch.cpp), after their
// own RLIMIT_RTPRIO: the stage with Nano's nice and memlock limits, the game with none.
#pragma once

#include <sys/resource.h>
#include <sys/types.h>

#include <string>
#include <vector>

#include "core/Accounts.h"

namespace thimsy {
namespace session {

// In the child, before exec. false with *err ("<step>: <strerror>") when a step fails; the caller's
// preExec then returns false and the child exits 126.
bool dropPrivileges(bool asNano, uid_t uid, gid_t gid, std::string* err);

// A UserLimits value as setrlimit takes it: kNoLimit is RLIM_INFINITY, any other the number.
rlim_t rlimitFor(long long value);
// setrlimit for each limit that is not negative (soft and hard alike, rlimitFor's value).
bool applyLimits(const UserLimits& limits, std::string* err);
// setgroups(groups), setresgid, setresuid, then checks that no id was left as root. Every capability
// goes with uid 0 (no ambient set is raised).
bool becomeUser(uid_t uid, gid_t gid, const std::vector<gid_t>& groups, std::string* err);
// applyLimits (a limit that cannot be set is written to stderr, the child's log, and skipped),
// becomeUser and no_new_privs.
bool dropToUser(const UserCreds& creds, std::string* err);
// Deletes the files "core.*" in folder (kNanoCoreDir) but the one named keep: the memory of a helper of
// Nano's that crashed, whose room Nano's own may need. The folder is nano's, so no link is followed.
void dropOtherCores(const std::string& folder, const std::string& keep);
// Gives uid the pipes among this process's fds 0, 1 and 2, so that it may open them again by name
// (/dev/stdout, /proc/self/fd/1). Anything else there (a log file, /dev/null, a terminal) keeps its
// owner. As root, before dropToUser.
bool givePipes(uid_t uid, std::string* err);

}  // namespace session
}  // namespace thimsy
