// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Network shares' system calls (SHARES; core/ShareMounts.h has the decisions): the tmpfs under the
// shares, a mount attempt in a child, a lazy unmount, the mount table and the network's state.
//
// A mount attempt can take tens of seconds (a server that does not answer, NFS's timeouts), and the
// session's thread must not wait (core/Module.h). So each attempt runs in a child the session
// starts and reaps (Context::spawn): the child resolves the server's name (getaddrinfo: the kernel's
// clients take an address only), calls mount(2) with ShareMounts' calls in turn, and exits with the
// result (ShareMounts' exitCodeFor). The child never execs: SpawnSpec::preExec does the work and
// ends the process. It logs what it tried, without the password, to /run/thimsy/log/shares.log.
//
// On fake hardware (--fake-hw) the same child runs the tool directory's mount program instead of
// mount(2) (with the password redacted; its exit status stands for the errno), umount -l replaces
// umount2, and /mnt/shares is made as a folder under the root, not mounted. Every path is under
// the session's root, so the E2E runs it as is.
#pragma once

#include <sys/types.h>

#include <functional>
#include <memory>
#include <string>

#include "core/ShareMounts.h"

namespace thimsy {
namespace session {

class Context;

namespace shares {

class ShareIo {
 public:
    // ok and error as Planner::mountDone takes them.
    using DoneFn = std::function<void(bool ok, Error error)>;

    virtual ~ShareIo() = default;

    // /mnt/shares ready for mount points: a tmpfs (mode 0755, 64 KiB) over the root's empty folder,
    // made shared so Nano's mount namespace (core/NanoJail.h, a slave of the session's) sees what is
    // mounted under it. Nothing when it is there already. False with *err when it cannot be made.
    virtual bool prepareRoot(std::string* err) = 0;
    // /proc/self/mountinfo's text ("" when unreadable).
    virtual std::string mountInfo() = 0;
    // Starts an attempt to mount c at mountPoint (/mnt/shares/<name>); done runs on the session's
    // loop when it ends. The child's pid, or -1 when it could not start (done is not called).
    virtual pid_t startMount(const Config& c, const std::string& mountPoint, DoneFn done) = 0;
    // Ends an attempt that takes too long (SIGKILL to its process group). Its done still runs.
    virtual void cancel(pid_t pid) = 0;
    // Takes the share at mountPoint down at once (MNT_DETACH: open files keep working until closed,
    // nothing waits on the server) and removes its folder. False with *err when the kernel refused.
    virtual bool unmount(const std::string& mountPoint, std::string* err) = 0;
    // Whether the device has a network (ShareMounts' networkFrom on /proc/net/route,
    // /proc/net/if_inet6 and each interface's operstate).
    virtual NetState network() = 0;
};

// The device's (mount(2), umount2) or, with ctx.fakeHw(), the fake hardware's (the tool directory's
// mount and umount). ctx must outlive it.
std::unique_ptr<ShareIo> makeShareIo(Context& ctx);

}  // namespace shares
}  // namespace session
}  // namespace thimsy
