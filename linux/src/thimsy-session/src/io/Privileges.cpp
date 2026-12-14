// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Privileges.h"

#include <errno.h>
#include <grp.h>
#include <linux/capability.h>
#include <linux/securebits.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace thimsy {
namespace session {
namespace {

bool fail(std::string* err, const std::string& what) {
    *err = what + ": " + strerror(errno);
    return false;
}

}  // namespace

bool dropPrivileges(bool asNano, uid_t uid, gid_t gid, std::string* err) {
    if (asNano) {
        if (setgroups(0, nullptr) != 0) return fail(err, "setgroups");
        if (setresgid(gid, gid, gid) != 0) return fail(err, "setresgid");
        if (setresuid(uid, uid, uid) != 0) return fail(err, "setresuid");
    } else {
        // Root that execs gains no capability, and cannot get one back.
        const unsigned long bits = SECBIT_NOROOT | SECBIT_NOROOT_LOCKED | SECBIT_NO_SETUID_FIXUP |
                                   SECBIT_NO_SETUID_FIXUP_LOCKED | SECBIT_KEEP_CAPS_LOCKED;
        if (prctl(PR_SET_SECUREBITS, bits, 0, 0, 0) != 0) return fail(err, "securebits");
        for (unsigned long cap = 0; cap < 64; cap++) {
            if (prctl(PR_CAPBSET_DROP, cap, 0, 0, 0) != 0) {
                if (errno == EINVAL) break;   // past the kernel's last capability
                return fail(err, "drop capability " + std::to_string(cap));
            }
        }
        struct __user_cap_header_struct hdr;
        memset(&hdr, 0, sizeof hdr);
        hdr.version = _LINUX_CAPABILITY_VERSION_3;
        hdr.pid = 0;
        struct __user_cap_data_struct data[_LINUX_CAPABILITY_U32S_3];
        memset(data, 0, sizeof data);
        if (syscall(SYS_capset, &hdr, data) != 0) return fail(err, "capset");
        prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0);
    }
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return fail(err, "no_new_privs");
    return true;
}

}  // namespace session
}  // namespace thimsy
