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
#pragma once

#include <sys/types.h>

#include <string>

namespace thimsy {
namespace session {

// In the child, before exec. false with *err ("<step>: <strerror>") when a step fails; the caller's
// preExec then returns false and the child exits 126.
bool dropPrivileges(bool asNano, uid_t uid, gid_t gid, std::string* err);

}  // namespace session
}  // namespace thimsy
