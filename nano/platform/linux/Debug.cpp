// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// Linux's debugging credential rule (platform/seams/Debug.h; parity-14): the
// session answers debug:password-set (yes as "ok", no as "error:no") without
// Nano reading the hash file, and the password goes to thimsy-ssh-passwd
// --stdin on a pipe, so only its hash is kept.
#include "platform/seams/Debug.h"

#include <cerrno>
#include <cstring>
#include <string>

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "SysSeams.h"

namespace nanoseam {
namespace debug {

bool passwordSet() {
    std::string error;
    const nanolinux::sysseams::Answer a =
        nanolinux::sysseams::requestAndWait("debug:password-set", 2000, &error);
    // Unanswered (no session): fail closed, the switch stays off.
    return a == nanolinux::sysseams::Answer::Ok;
}

bool setPassword(const std::string& text) {
    if (text.empty() || text.find('\n') != std::string::npos) return false;
    int fds[2];
    if (pipe(fds) != 0) return false;
    const pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    if (pid == 0) {
        dup2(fds[0], STDIN_FILENO);
        close(fds[0]);
        close(fds[1]);
        execl("/usr/sbin/thimsy-ssh-passwd", "thimsy-ssh-passwd", "--stdin", (char*)nullptr);
        _exit(127);
    }
    close(fds[0]);
    const std::string line = text + "\n";
    const ssize_t n = write(fds[1], line.data(), line.size());
    close(fds[1]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return false;
    }
    if (n != (ssize_t)line.size() || !WIFEXITED(status) || WEXITSTATUS(status) != 0) return false;
    // The hash is stored; the session puts it into the running SSH (D50ssh password).
    nanolinux::sysseams::request("debug:password-changed");
    return true;
}

const char* helpText(const char* label) {
    if (label == nullptr) return nullptr;
    if (std::strcmp(label, "USB Debugging") == 0)
        return "Log in over SSH with the password or key you set, through the USB cable.";
    if (std::strcmp(label, "Wireless Debugging") == 0)
        return "Log in over SSH with the password or key you set, over Wi-Fi on a network you allow.";
    return nullptr;
}

void setPasswordSetForTest(bool) {}

}  // namespace debug
}  // namespace nanoseam
