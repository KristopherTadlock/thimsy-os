// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// AF_UNIX SOCK_SEQPACKET helpers for stage.sock and the launch channel: packets with file
// descriptors (SCM_RIGHTS), the peer's credentials, and the listening socket.
#pragma once

#include <sys/types.h>

#include <string>
#include <vector>

namespace thimsy {
namespace stage {

constexpr size_t kMaxPacket = 512;
constexpr size_t kMaxFds = 4;

// Receives one packet and the fds it carries (close-on-exec), without waiting. Returns the packet's
// length (> 0), 0 at end of stream, or -1 with errno (EAGAIN: nothing waiting). A packet longer
// than kMaxPacket is cut (MSG_TRUNC) and fds beyond kMaxFds are closed (MSG_CTRUNC).
ssize_t recvPacket(int fd, std::string* text, std::vector<int>* fds);

// Sends one packet with fds, without waiting and without SIGPIPE. False with errno on failure.
bool sendPacket(int fd, const std::string& text, const std::vector<int>& fds = {});

// The peer's uid (SO_PEERCRED); false when it cannot be read.
bool peerUid(int fd, uid_t* uid, pid_t* pid);

// Binds and listens on path (a stale socket file there is removed first), non-blocking and
// close-on-exec, mode 0666: the caller asks each peer who it is (peerUid). -1 with *err on failure.
int listenSeqpacket(const std::string& path, std::string* err);

// Accepts one connection, non-blocking and close-on-exec; -1 with errno.
int acceptConnection(int listenFd);

}  // namespace stage
}  // namespace thimsy
