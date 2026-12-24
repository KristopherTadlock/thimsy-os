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
// WebDAV and FTP (WEBDAV; DECISIONS.md CU-WEBDAV) go to thimsy-sharefs, a FUSE client that keeps
// running while the share is mounted, so the attempt is the client itself, a child of the session:
//   1. the session opens /dev/fuse, two pipes (the client's status, the session's "go") and a third
//      with the password in it, and makes the slot's spool folder (owned by nano, mode 0700);
//   2. it starts kFuseClientPath with them as descriptors 3 to 6 (ShareMounts.h's kFuseFd ...),
//      as nano (uid and gid 1000, no other groups, no new privileges): the client never runs as root;
//   3. the client reaches the server and signs in; it writes "probed" on its status pipe, or exits
//      with the error's code (20 + the Error) when it cannot;
//   4. on "probed" the session mounts "fuse.thimsy-sharefs" at /mnt/shares/<name> with the opened
//      /dev/fuse (mount(2) does not wait on the client: the kernel queues its first request), writes
//      "go", and the attempt is done (mounted);
//   5. the client serves the mount until it is taken down (the kernel ends its session once the
//      lazy unmount lets go of the mount) or it is stopped. A client that ends while its mount is
//      the slot's is reported to LostFn, so the dead mount comes down and the slot is tried again.
// So no network data is ever parsed as root, and a mount appears only after the server answered.
//
// On fake hardware (--fake-hw) the same child runs the tool directory's mount program instead of
// mount(2) (with the password redacted; its exit status stands for the errno), umount -l replaces
// umount2, and /mnt/shares is made as a folder under the root, not mounted. Every path is under
// the session's root, so the E2E runs it as is. thimsy-sharefs is the tool directory's (a script
// standing in for it), given /dev/null for /dev/fuse, started as the session's own user, and its
// mount is the tool directory's mount with -t fuse.thimsy-sharefs and the options for fd 3.
#pragma once

#include <sys/types.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/ShareMounts.h"

namespace thimsy {
namespace session {

class Context;

namespace shares {

class ShareIo {
 public:
    // ok and error as Planner::mountDone takes them.
    using DoneFn = std::function<void(bool ok, Error error)>;
    // A WebDAV or FTP share's client ended while its mount was up (Planner::lost).
    using LostFn = std::function<void(const std::string& mountPoint, Error error)>;

    virtual ~ShareIo() = default;

    // /mnt/shares ready for mount points: a tmpfs (mode 0755, 64 KiB) over the root's empty folder,
    // made shared so Nano's mount namespace (core/NanoJail.h, a slave of the session's) sees what is
    // mounted under it. Nothing when it is there already. False with *err when it cannot be made.
    virtual bool prepareRoot(std::string* err) = 0;
    // /proc/self/mountinfo's text ("" when unreadable).
    virtual std::string mountInfo() = 0;
    // Starts an attempt to mount c at mountPoint (/mnt/shares/<name>); done runs on the session's
    // loop when it ends. The child's pid, or -1 when it could not start (done is not called). For a
    // WebDAV or FTP share the child is thimsy-sharefs, which stays: lost runs if it ends while its
    // mount is up (never after unmount took that mount down).
    virtual pid_t startMount(const Config& c, const std::string& mountPoint, DoneFn done, LostFn lost) = 0;
    // Ends an attempt that takes too long (SIGKILL to its process group). Its done still runs.
    virtual void cancel(pid_t pid) = 0;
    // Takes everything mounted at mountPoint down at once (MNT_DETACH: open files keep working until
    // closed) and removes its folder, without waiting for the server (detachAside). False with *err when
    // the kernel refused.
    // A thimsy-sharefs client serving it is left to end on its own once the mount is let go.
    virtual bool unmount(const std::string& mountPoint, std::string* err) = 0;
    // Whether the image can mount WebDAV and FTP shares: thimsy-sharefs and /dev/fuse are there
    // (fake hardware: the tool directory has a thimsy-sharefs).
    virtual bool fuseClientAvailable() = 0;
    // A descriptor the ShareIo watches through the module's Context is ready (Module::onFdReady).
    virtual void fdReady(int /*fd*/, int /*id*/) {}
    // The session stops: SIGTERM to every thimsy-sharefs client still running.
    virtual void stopClients() {}
    // Whether the device has a network (ShareMounts' networkFrom on /proc/net/route,
    // /proc/net/if_inet6 and each interface's operstate).
    virtual NetState network() = 0;
};

// mkdir -p for a folder root makes and then gives to uid:gid with mode 0700 (a client's spool), never
// following a link on the way (CU-WEBDAV-12): the data partition can be edited on a PC, and a link
// anywhere in the path would have root hand the link's target to that user. False with *err when a
// part of the path is a link or not a folder; what a link leads to is left as it was.
bool makePrivateDir(const std::string& path, uid_t uid, gid_t gid, std::string* err);

// Takes every mount off a folder without the session waiting on the server behind it. The caller of a
// lazy umount2 is the one that says goodbye to the server when nothing has a file open, and for a server
// that has gone (Wi-Fi lost, a NAS switched off) that lasts minutes. So each call is made in a child,
// and this returns once the mount is off the folder; it gives a server that answers a moment for its
// goodbye. A child still waiting is left to end by itself. mounts: how many mounts the folder has now;
// detach: takes the top one off (in the child), 0 or an errno. False with *err when one stays.
bool detachAside(const std::function<int()>& mounts, const std::function<int()>& detach, std::string* err);

// Of a server's addresses, in order, the first where something accepts a connection on port within
// timeoutMs; the first of all when none does, or when there is only one (then nothing is asked).
std::string firstAnswering(const std::vector<std::string>& addresses, int port, int timeoutMs);

// The device's (mount(2), umount2) or, with ctx.fakeHw(), the fake hardware's (the tool directory's
// mount and umount). ctx must outlive it.
std::unique_ptr<ShareIo> makeShareIo(Context& ctx);

}  // namespace shares
}  // namespace session
}  // namespace thimsy
