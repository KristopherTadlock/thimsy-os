// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Privileges.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/capability.h>
#include <linux/securebits.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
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

rlim_t rlimitFor(long long value) { return value == kNoLimit ? RLIM_INFINITY : static_cast<rlim_t>(value); }

bool applyLimits(const UserLimits& limits, std::string* err) {
    // Each is tried; *err names every one that failed.
    std::string failed;
    auto set = [&](int resource, long long value, const char* name) {
        if (value < 0) return;
        struct rlimit rl;
        rl.rlim_cur = rlimitFor(value);
        rl.rlim_max = rl.rlim_cur;
        if (setrlimit(resource, &rl) != 0) {
            failed += std::string(failed.empty() ? "" : ", ") + name + ": " + strerror(errno);
        }
    };
    set(RLIMIT_RTPRIO, limits.rtprio, "RLIMIT_RTPRIO");
    set(RLIMIT_NICE, limits.nice, "RLIMIT_NICE");
    set(RLIMIT_MEMLOCK, limits.memlockBytes, "RLIMIT_MEMLOCK");
    set(RLIMIT_CORE, limits.coreBytes, "RLIMIT_CORE");
    if (failed.empty()) return true;
    if (err) *err = failed;
    return false;
}

bool becomeUser(uid_t uid, gid_t gid, const std::vector<gid_t>& groups, std::string* err) {
    if (setgroups(groups.size(), groups.empty() ? nullptr : groups.data()) != 0) return fail(err, "setgroups");
    if (setresgid(gid, gid, gid) != 0) return fail(err, "setresgid");
    if (setresuid(uid, uid, uid) != 0) return fail(err, "setresuid");
    uid_t r = 0, e = 0, s = 0;
    gid_t rg = 0, eg = 0, sg = 0;
    if (getresuid(&r, &e, &s) != 0 || getresgid(&rg, &eg, &sg) != 0 || r != uid || e != uid || s != uid ||
        rg != gid || eg != gid || sg != gid) {
        errno = EPERM;
        return fail(err, "the ids did not change");
    }
    return true;
}

bool dropToUser(const UserCreds& creds, std::string* err) {
    // A limit that cannot be raised costs speed, not safety: said in the child's log, and the start
    // goes on. The user change is not optional.
    std::string limitErr;
    if (!applyLimits(creds.limits, &limitErr)) {
        const std::string msg = "thimsy-session: " + limitErr + ": started without it\n";
        ssize_t n = write(2, msg.data(), msg.size());
        (void)n;
    }
    if (!becomeUser(creds.uid, creds.gid, creds.groups, err)) return false;
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return fail(err, "no_new_privs");
    return true;
}

bool dropPrivileges(bool asNano, uid_t uid, gid_t gid, std::string* err) {
    if (asNano) {
        if (!becomeUser(uid, gid, {}, err)) return false;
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

void dropOtherCores(const std::string& folder, const std::string& keep) {
    const int fd = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return;
    DIR* d = fdopendir(fd);
    if (!d) {
        close(fd);
        return;
    }
    std::vector<std::string> names;
    while (const struct dirent* e = readdir(d)) {
        const std::string name = e->d_name;
        if (name.rfind("core.", 0) == 0 && name != keep) names.push_back(name);
    }
    for (const std::string& name : names) unlinkat(dirfd(d), name.c_str(), 0);
    closedir(d);
}

bool givePipes(uid_t uid, std::string* err) {
    for (int fd = 0; fd <= 2; ++fd) {
        struct stat st;
        if (fstat(fd, &st) != 0 || !S_ISFIFO(st.st_mode)) continue;
        if (st.st_uid != uid && fchown(fd, uid, static_cast<gid_t>(-1)) != 0) {
            if (err) *err = "stdio pipe " + std::to_string(fd) + ": " + strerror(errno);
            return false;
        }
    }
    return true;
}

}  // namespace session
}  // namespace thimsy
