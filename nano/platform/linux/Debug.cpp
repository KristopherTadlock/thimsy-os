// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// Linux's debugging credential rule (platform/seams/Debug.h; parity-14). Nano runs as user nano
// with no_new_privs (OA-27): it can neither write root's hash (ssh/ is root's, 0700) nor bind the
// shadow, so the session sets the password. Nano writes the text to a new 0600 file of its own
// folder, /run/thimsy/nano/sshpw.<16 hex nonce> (O_CREAT | O_EXCL | O_NOFOLLOW), and asks
// debug:set-password:<nonce>; the session takes the file (and removes it), pipes the line to
// thimsy-ssh-passwd --stdin as root and answers once it ends. Nano removes the file on any end, so
// none is left. Whether root has a password or key of the user's own is the session's
// sys.thimsy.ssh.credential, read without waiting; unset reads as no.
#define LOG_TAG "ThimsyDebug"

#include "platform/seams/Debug.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <unistd.h>

#include <cutils/properties.h>
#include <log/log.h>

#include "SysSeams.h"

namespace nanoseam {
namespace debug {
namespace {

constexpr const char kCredentialKey[] = "sys.thimsy.ssh.credential";
constexpr const char kNanoDir[] = "/run/thimsy/nano";
// dropbear refuses every login with a longer one (DROPBEAR_MAX_PASSWORD_LEN, its src/sysoptions.h, in
// 2026.94 as Buildroot 2026.08.2 has it); thimsy-ssh-passwd has the same limit. In bytes.
constexpr size_t kMaxPassword = 100;
// thimsy-ssh-passwd hashes, syncs and puts the hash into a running SSH (D50ssh password, which
// may wait for a D50ssh start's host key): generous, on a worker thread.
constexpr int kSetTimeoutMs = 30000;
// The session's answer to the published default password (its modules/debug.rs, PUBLIC_ANSWER).
constexpr const char kPublicAnswer[] = "public password";

// Nano's own folder; THIMSY_NANO_RUN_DIR names another for the tests.
std::string runDir() {
    const char* d = getenv("THIMSY_NANO_RUN_DIR");
    return (d != nullptr && *d != '\0') ? std::string(d) : std::string(kNanoDir);
}

bool freshNonce(std::string* out) {
    unsigned char raw[8];
    const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const ssize_t n = read(fd, raw, sizeof raw);
    close(fd);
    if (n != (ssize_t)sizeof raw) return false;
    static const char kHex[] = "0123456789abcdef";
    out->clear();
    for (unsigned char b : raw) {
        out->push_back(kHex[b >> 4]);
        out->push_back(kHex[b & 0xf]);
    }
    return true;
}

bool writeAll(int fd, const char* p, size_t n) {
    while (n > 0) {
        const ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return false;
        p += w;
        n -= (size_t)w;
    }
    return true;
}

}  // namespace

bool passwordSet() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(kCredentialKey, v, "0");
    return strcmp(v, "1") == 0;
}

SetResult setPassword(const std::string& text) {
    // One line, as thimsy-ssh-passwd --stdin reads it (a CR would be cut off at its end).
    if (text.empty() || text.find_first_of(std::string("\n\r\0", 3)) != std::string::npos) return SetResult::Failed;
    if (text.size() > kMaxPassword) return SetResult::TooLong;
    std::string nonce;
    if (!freshNonce(&nonce)) {
        ALOGW("debug: no random nonce; the password was not set");
        return SetResult::Failed;
    }
    const std::string path = runDir() + "/sshpw." + nonce;
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        ALOGW("debug: cannot make %s: %s", path.c_str(), strerror(errno));
        return SetResult::Failed;
    }
    std::string line = text + "\n";
    const bool written = writeAll(fd, line.data(), line.size());
    std::fill(line.begin(), line.end(), '\0');
    close(fd);
    if (!written) {
        unlink(path.c_str());
        return SetResult::Failed;
    }
    std::string error;
    const nanolinux::sysseams::Answer a =
        nanolinux::sysseams::requestAndWait("debug:set-password:" + nonce, kSetTimeoutMs, &error);
    // The session removed it when it took it; after a refusal or no answer it goes here.
    unlink(path.c_str());
    if (a != nanolinux::sysseams::Answer::Ok) {
        ALOGW("debug: the password was not set: %s",
              a == nanolinux::sysseams::Answer::Error ? error.c_str() : "the session did not answer");
        const bool isPublic = a == nanolinux::sysseams::Answer::Error && error == kPublicAnswer;
        return isPublic ? SetResult::Public : SetResult::Failed;
    }
    return SetResult::Ok;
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
