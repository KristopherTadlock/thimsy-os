// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/LaunchViews.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sched.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>

#include "core/Accounts.h"
#include "io/DriveCovers.h"
#include "io/Mounter.h"

// The new mount API's numbers and constants, as io/Idmap.cpp has them (the reasons are there).
#ifndef __NR_open_tree
#define __NR_open_tree 428
#endif
#ifndef __NR_move_mount
#define __NR_move_mount 429
#endif
#ifndef __NR_mount_setattr
#define __NR_mount_setattr 442
#endif

namespace thimsy {
namespace session {
namespace {

constexpr unsigned kOpenTreeClone = 1;            // OPEN_TREE_CLONE
constexpr unsigned kAtRecursive = 0x8000;         // AT_RECURSIVE
constexpr unsigned kMoveFromEmptyPath = 0x4;      // MOVE_MOUNT_F_EMPTY_PATH
constexpr unsigned kMoveToEmptyPath = 0x40;       // MOVE_MOUNT_T_EMPTY_PATH
constexpr uint64_t kAttrRdonly = 0x00000001;      // MOUNT_ATTR_RDONLY
constexpr uint64_t kAttrNosuid = 0x00000002;      // MOUNT_ATTR_NOSUID
constexpr uint64_t kAttrNodev = 0x00000004;       // MOUNT_ATTR_NODEV
constexpr uint64_t kAttrNoexec = 0x00000008;      // MOUNT_ATTR_NOEXEC
constexpr uint64_t kAttrIdmap = 0x00100000;       // MOUNT_ATTR_IDMAP
constexpr uint64_t kAttrNosymfollow = 0x00200000; // MOUNT_ATTR_NOSYMFOLLOW

struct ViewAttr {
    uint64_t attrSet;
    uint64_t attrClr;
    uint64_t propagation;
    uint64_t usernsFd;
};
static_assert(sizeof(ViewAttr) == 32, "struct mount_attr is 32 bytes (MOUNT_ATTR_SIZE_VER0)");

constexpr unsigned long kViewFlags = MS_NOSUID | MS_NODEV;
constexpr unsigned long kEmptyFlags = MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC;
constexpr const char* kEmptyOptions = "size=4k,nr_inodes=4,mode=0555";
// The config folder's cover: a few folders and links, all root's.
constexpr const char* kCoverOptions = "size=64k,nr_inodes=32,mode=0755";
constexpr int kMaxGiveDepth = 32;   // folders in folders that giveFolder enters; each holds descriptors

bool fail(std::string* err, const std::string& why) {
    if (err) *err = why;
    return false;
}

class RealViewSys : public ViewSys {
 public:
    int openFolder(const std::string& path, int* fd) override {
        std::string last;
        int parent = -1;
        int e = openParent(path, &parent, &last);
        if (e != 0) return e;
        if (last.empty()) {   // "/"
            *fd = parent;
            return 0;
        }
        const int f = openat(parent, last.c_str(), kWalk);
        e = f < 0 ? errno : 0;
        close(parent);
        if (e == 0) *fd = f;
        return e;
    }

    int makeFolder(const std::string& path, unsigned uid, unsigned gid, mode_t mode) override {
        std::string last;
        int parent = -1;
        int e = openParent(path, &parent, &last);
        if (e != 0) return e;
        struct stat st;
        if (fstatat(parent, last.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0) {
            if (S_ISDIR(st.st_mode)) {
                close(parent);
                return 0;
            }
            if (unlinkat(parent, last.c_str(), 0) != 0) {
                e = errno;
                close(parent);
                return e;
            }
        }
        // 0700 and root's until it is given away, on its own descriptor.
        int f = -1;
        if (mkdirat(parent, last.c_str(), 0700) != 0 ||
            (f = openat(parent, last.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)) < 0) {
            e = errno;
            close(parent);
            return e;
        }
        close(parent);
        if (fchown(f, uid, gid) != 0 || fchmod(f, mode) != 0) e = errno;
        close(f);
        return e;
    }

    int giveFolder(const std::string& path, unsigned uid, unsigned gid) override {
        std::string last;
        int parent = -1;
        int e = openParent(path, &parent, &last);
        if (e != 0) return e;
        const int f = openat(parent, last.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        e = f < 0 ? errno : 0;
        close(parent);
        if (e != 0) return e;
        struct stat st;
        e = fstat(f, &st) != 0 ? errno : giveContents(f, st.st_dev, uid, gid, kMaxGiveDepth);
        if (e == 0 && fchown(f, uid, gid) != 0) e = errno;
        close(f);
        return e;
    }

    int cloneTree(int folderFd, bool withMounts, int* treeFd) override {
        const unsigned below = withMounts ? kAtRecursive : 0;
        const long f = syscall(__NR_open_tree, folderFd, "", kOpenTreeClone | AT_EMPTY_PATH | O_CLOEXEC | below);
        if (f < 0) return errno;
        *treeFd = static_cast<int>(f);
        return 0;
    }

    int setTree(int treeFd, int nsFd, unsigned long flags, bool follow) override {
        ViewAttr a = {};
        viewMarks(flags, &a.attrSet, &a.attrClr);
        a.propagation = follow ? MS_SLAVE : MS_PRIVATE;
        if (nsFd >= 0) {
            a.attrSet |= kAttrIdmap;
            a.usernsFd = static_cast<uint64_t>(nsFd);
        }
        return syscall(__NR_mount_setattr, treeFd, "", AT_EMPTY_PATH, &a, sizeof a) == 0 ? 0 : errno;
    }

    int readLink(const std::string& path, std::string* target) override {
        char buf[PATH_MAX];
        const ssize_t n = readlink(path.c_str(), buf, sizeof buf);
        if (n < 0) return errno;
        target->assign(buf, static_cast<size_t>(n));
        return 0;
    }

    void closeFd(int fd) override { close(fd); }

    int newNamespace() override {
        if (unshare(CLONE_NEWNS) != 0) return errno;
        return mount(nullptr, "/", nullptr, MS_REC | MS_SLAVE, nullptr) == 0 ? 0 : errno;
    }

    int attach(int treeFd, const std::string& path) override {
        int at = -1;
        int e = openFolder(path, &at);
        if (e != 0) return e;
        if (syscall(__NR_move_mount, treeFd, "", at, "", kMoveFromEmptyPath | kMoveToEmptyPath) != 0) e = errno;
        close(at);
        return e;
    }

    int mountTmpfs(const std::string& path, unsigned long flags, const std::string& options) override {
        int at = -1;
        int e = openFolder(path, &at);
        if (e != 0) return e;
        if (mount("tmpfs", fdPath(at).c_str(), "tmpfs", flags, options.c_str()) != 0) e = errno;
        close(at);
        return e;
    }

    int makeReadOnly(const std::string& path) override {
        int at = -1;
        int e = openFolder(path, &at);
        if (e != 0) return e;
        if (mount(nullptr, fdPath(at).c_str(), nullptr,
                  MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr) != 0) {
            e = errno;
        }
        close(at);
        return e;
    }

    int makeDir(const std::string& path) override {
        if (mkdir(path.c_str(), 0755) != 0) return errno;
        return chmod(path.c_str(), 0755) == 0 ? 0 : errno;   // whatever the umask is
    }

    int makeLink(const std::string& target, const std::string& path) override {
        return symlink(target.c_str(), path.c_str()) == 0 ? 0 : errno;
    }

    int detach(const std::string& path) override {
        return umount2(path.c_str(), MNT_DETACH | UMOUNT_NOFOLLOW) == 0 ? 0 : errno;
    }

    int coverDrive(const std::string& path) override { return session::coverDrive(path); }

 private:
    static constexpr int kWalk = O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;

    static std::string fdPath(int fd) { return "/proc/self/fd/" + std::to_string(fd); }

    // What is in the folder, for giveFolder; the folder stays the caller's to give and to close. Each
    // name is opened first and given by its descriptor, so a name swapped meanwhile changes nothing.
    // The rest is given when one fails; the first error comes back.
    static int giveContents(int folder, dev_t dev, unsigned uid, unsigned gid, int depth) {
        if (depth <= 0) return ELOOP;
        const int again = openat(folder, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);   // closedir closes it
        if (again < 0) return errno;
        DIR* d = fdopendir(again);
        if (!d) {
            const int e = errno;
            close(again);
            return e;
        }
        int first = 0;
        for (;;) {
            errno = 0;
            const struct dirent* n = readdir(d);
            if (!n) {
                if (first == 0) first = errno;
                break;
            }
            if (strcmp(n->d_name, ".") == 0 || strcmp(n->d_name, "..") == 0) continue;
            const int e = giveName(folder, n->d_name, dev, uid, gid, depth);
            if (first == 0 && e != ENOENT) first = e;   // ENOENT: deleted meanwhile
        }
        closedir(d);
        return first;
    }

    static int giveName(int folder, const char* name, dev_t dev, unsigned uid, unsigned gid, int depth) {
        const int f = openat(folder, name, O_PATH | O_NOFOLLOW | O_CLOEXEC);
        if (f < 0) return errno;
        struct stat st;
        int e = fstat(f, &st) != 0 ? errno : 0;
        if (e == 0 && st.st_dev == dev && (S_ISDIR(st.st_mode) || st.st_nlink == 1)) {
            if (S_ISDIR(st.st_mode)) e = giveContents(f, dev, uid, gid, depth - 1);
            if (e == 0 && fchownat(f, "", uid, gid, AT_EMPTY_PATH | AT_SYMLINK_NOFOLLOW) != 0) e = errno;
        }
        close(f);
        return e;
    }

    // The folder that holds path's last part, and that part ("" for "/").
    static int openParent(const std::string& path, int* parent, std::string* last) {
        if (path.empty() || path[0] != '/') return EINVAL;
        int at = open("/", kWalk);
        if (at < 0) return errno;
        std::string part;
        size_t pos = 1;
        while (pos < path.size()) {
            size_t slash = path.find('/', pos);
            if (slash == std::string::npos) slash = path.size();
            const std::string next = path.substr(pos, slash - pos);
            pos = slash + 1;
            if (next.empty() || next == "." || next == "..") {
                close(at);
                return EINVAL;
            }
            if (!part.empty()) {
                const int f = openat(at, part.c_str(), kWalk);
                const int e = errno;
                close(at);
                if (f < 0) return e;
                at = f;
            }
            part = next;
        }
        *parent = at;
        *last = part;
        return 0;
    }
};

// A copy of the folder at path for the launch, *treeFd. nsFd < 0: its ids as they are. drive: with the
// mounts on it, those to come too.
int viewOf(ViewSys& sys, const std::string& path, int nsFd, unsigned long flags, int* treeFd, bool drive = false) {
    int folder = -1;
    int e = sys.openFolder(path, &folder);
    if (e != 0) return e;
    int tree = -1;
    e = sys.cloneTree(folder, drive, &tree);
    sys.closeFd(folder);
    if (e != 0) return e;
    e = sys.setTree(tree, nsFd, flags, drive);
    if (e != 0) {
        sys.closeFd(tree);   // a copy left detached goes with its last descriptor
        return e;
    }
    *treeFd = tree;
    return 0;
}

// The view of an ext drive the session mounted idmapped, or of its folder `root`: the device again, at the
// private staging point, whose ids are the drive's own.
bool remappedDrive(const ViewContext& ctx, const LaunchViewPlan& plan, const LaunchDrive& d, const std::string& root,
                   unsigned long flags, int* treeFd, std::string* err) {
    bool staged = false;
    for (const MountInfo& m : ctx.mountInfo) staged = staged || m.mountPoint == ctx.stageRoot;
    if (!staged) return fail(err, "no private staging point");
    const size_t slash = d.device.rfind('/');
    const std::string at =
        ctx.stageRoot + "/view-" + (slash == std::string::npos ? d.device : d.device.substr(slash + 1));
    int e = ctx.mounts.makeDir(at);
    if (e != 0) return fail(err, "make " + at + ": " + strerror(e));
    const unsigned long ro = d.readOnly ? static_cast<unsigned long>(MS_RDONLY) : 0ul;
    e = ctx.mounts.mount(d.device, at, d.fs, (flags & ~kMayExec) | ro, "");
    if (e != 0) return fail(err, "second mount: " + std::string(strerror(e)));
    unsigned uid = 0, gid = 0;
    int ns = -1;
    bool ok = true;
    e = ctx.mounts.ownerOf(at, &uid, &gid);
    if (e != 0) ok = fail(err, std::string("its owner: ") + strerror(e));
    if (ok) ok = ctx.namespaces.forOwner(plan, uid, gid, &ns, err);
    if (ok) {
        e = viewOf(ctx.sys, root == "/" ? at : at + root, ns, flags, treeFd);
        if (e != 0) ok = fail(err, std::string("its view: ") + strerror(e));
    }
    if (ns >= 0) ctx.sys.closeFd(ns);
    ctx.mounts.umount(at, MNT_DETACH);   // the file system stays mounted through the copy
    return ok;
}

// The view of a drive, or of its folder `root` that is mounted at d.path (the ports'): -1 with *why.
int driveView(const ViewContext& ctx, const LaunchViewPlan& plan, const LaunchDrive& d, const std::string& root,
              int nanoNs, unsigned long flags, bool withMounts, std::string* why) {
    int tree = -1;
    if (d.mapped) return remappedDrive(ctx, plan, d, root, flags, &tree, why) ? tree : -1;
    // An ext drive of nano's own may have another group (a PC user's 1000:100): the map names it beside
    // nano's, as a file whose group is not in the map cannot be written.
    unsigned uid = 0, gid = 0;
    int own = -1;
    if (d.fs.compare(0, 3, "ext") == 0 && ctx.mounts.ownerOf(d.path, &uid, &gid) == 0 && uid == kNanoUid &&
        gid != kNanoGid && !ctx.namespaces.forOwner(plan, uid, gid, &own, why)) {
        ctx.log(d.path + "'s group is not mapped: " + *why);
    }
    const int e = viewOf(ctx.sys, d.path, own >= 0 ? own : nanoNs, flags, &tree, withMounts);
    if (own >= 0) ctx.sys.closeFd(own);
    if (e != 0) *why = strerror(e);
    return e == 0 ? tree : -1;
}

}  // namespace

ViewSys& realViewSys() {
    static RealViewSys sys;
    return sys;
}

void viewMarks(unsigned long flags, uint64_t* set, uint64_t* clear) {
    *set = *clear = 0;
    if (flags & MS_RDONLY) *set |= kAttrRdonly;
    if (flags & MS_NOSUID) *set |= kAttrNosuid;
    if (flags & MS_NODEV) *set |= kAttrNodev;
    if (flags & MS_NOEXEC) {
        *set |= kAttrNoexec;
    } else if (flags & kMayExec) {
        *clear |= kAttrNoexec;
    }
    *(flags & kNoSymFollow ? set : clear) |= kAttrNosymfollow;
}

int bindFollowing(ViewSys& sys, const std::string& from, const std::string& to, unsigned long flags) {
    int tree = -1;
    int e = viewOf(sys, from, -1, flags, &tree, true);
    if (e != 0) return e;
    e = sys.attach(tree, to);
    sys.closeFd(tree);
    return e;
}

ViewNamespaces::~ViewNamespaces() {
    for (const Kept& k : kept_) mounts_.closeFd(k.fd);
}

bool ViewNamespaces::forNano(const LaunchViewPlan& plan, int* fd, std::string* err) {
    for (const Kept& k : kept_) {
        if (k.uid == plan.uid) {
            *fd = k.fd;
            return true;
        }
    }
    int made = -1;
    if (!forOwner(plan, kNanoUid, kNanoGid, &made, err)) return false;
    kept_.push_back(Kept{plan.uid, made});
    *fd = made;
    return true;
}

bool ViewNamespaces::forOwner(const LaunchViewPlan& plan, unsigned uid, unsigned gid, int* fd, std::string* err) {
    return makeIdmapUserns(mounts_, idMapText(viewUidMap(plan, uid)), idMapText(viewGidMap(plan, gid)), fd, err);
}

PreparedViews::~PreparedViews() {
    for (const Tree& t : views) {
        if (t.fd >= 0) sys.closeFd(t.fd);
    }
    for (const Tree& t : drives) {
        if (t.fd >= 0) sys.closeFd(t.fd);
    }
    for (const Tree& t : execFolders) {
        if (t.fd >= 0) sys.closeFd(t.fd);
    }
    for (int fd : {emulatorFd, homeFd, tmpFd, busIdFd}) {
        if (fd >= 0) sys.closeFd(fd);
    }
}

std::shared_ptr<PreparedViews> prepareLaunchViews(const ViewContext& ctx, const LaunchViewPlan& plan,
                                                  std::string* err) {
    auto refuse = [err](const std::string& why) {
        fail(err, "the folders could not be prepared: " + why);
        return std::shared_ptr<PreparedViews>();
    };
    auto out = std::make_shared<PreparedViews>(ctx.sys);
    int ns = -1;
    std::string why;
    if (!ctx.namespaces.forNano(plan, &ns, &why)) return refuse(why);
    const unsigned long viewFlags = kViewFlags | (plan.noexec ? static_cast<unsigned long>(MS_NOEXEC) : 0ul);

    for (const LaunchView& v : plan.views) {
        int e = ctx.sys.makeFolder(v.path, kNanoUid, kNanoGid, v.makeMode);
        if (e != 0) return refuse(v.path + ": " + strerror(e));
        PreparedViews::Tree t;
        t.path = v.path;
        const MountInfo* on = nullptr;   // the topmost, listed last
        for (const MountInfo& m : ctx.mountInfo) on = m.mountPoint == v.path ? &m : on;
        t.mounted = on != nullptr;
        if (v.access != ViewAccess::Hidden) {
            const unsigned long ro = v.access == ViewAccess::ReadOnly ? static_cast<unsigned long>(MS_RDONLY) : 0ul;
            unsigned long flags = viewFlags | ro;
            if (!plan.noexec && v.exec == ViewExec::Yes) flags |= kMayExec;
            if (v.exec == ViewExec::No) flags |= MS_NOEXEC;
            if (on && on->fsType.compare(0, 3, "ext") == 0) {
                LaunchDrive d;
                d.path = v.path;
                d.device = on->source;
                d.fs = on->fsType;
                d.readOnly = hasMountOption(on->mountOptions, "ro");
                d.mapped = hasMountOption(on->mountOptions, "idmapped");
                t.fd = driveView(ctx, plan, d, on->root, ns, flags, false, &why);
                if (t.fd < 0) return refuse(v.path + ": " + why);
            } else {
                e = viewOf(ctx.sys, v.path, ns, flags, &t.fd);
                if (e != 0) return refuse(v.path + ": " + strerror(e));
            }
        }
        out->views.push_back(t);
    }

    if (!plan.emulatorHome.empty()) {
        const std::string& dir = plan.emulatorHome;
        PreparedViews::Tree t;
        t.path = dir;
        int e = viewOf(ctx.sys, dir, ns, viewFlags, &t.fd);
        if (e == ENOENT) {
            e = ctx.sys.makeFolder(dir, kNanoUid, kNanoGid, 0755);
            if (e == 0) e = viewOf(ctx.sys, dir, ns, viewFlags, &t.fd);
        }
        if (e == ELOOP || e == ENOTDIR) {
            // A link of the user's, to a drive say. makeFolder would remove it, and the saves behind it
            // would seem gone: it stays, and the program follows it as it is.
            ctx.log(dir + " is a link or a file: the launch has no view of its own there");
        } else if (e != 0) {
            return refuse(dir + ": " + strerror(e));
        } else {
            // Made over SSH it is root's, and may have been opened to the game since (chown, chmod). The
            // view maps nano's ids alone, and the kernel lets nobody write a file whose owner is not mapped.
            unsigned uid = 0, gid = 0;
            e = ctx.mounts.ownerOf(dir, &uid, &gid);
            if (e == 0 && (uid != kNanoUid || gid != kNanoGid)) {
                e = ctx.sys.giveFolder(dir, kNanoUid, kNanoGid);
                if (e == 0) {
                    ctx.log(dir + " was " + std::to_string(uid) + ":" + std::to_string(gid) +
                            "'s: given to nano with what is in it, so the program can write there");
                }
            }
            if (e == 0) {
                out->views.push_back(t);
            } else {
                // The plain mount lets the program do there what the folder's own mode does.
                ctx.sys.closeFd(t.fd);
                ctx.log(dir + " could not be given to nano (" + strerror(e) +
                        "): the program may not be able to save there; run chown -R nano:nano " + dir);
            }
        }
    }

    // The config folder's cover. It must have a place to go.
    int cover = -1;
    int e = ctx.sys.openFolder(kConfigFolder, &cover);
    if (e != 0) return refuse(std::string(kConfigFolder) + ": " + strerror(e));
    ctx.sys.closeFd(cover);
    std::string zone;
    if (ctx.sys.readLink(std::string(kConfigFolder) + "/localtime", &zone) != 0) zone.clear();
    out->zone = launchZoneTarget(zone);
    if (!plan.emulatorId.empty()) {
        // A definition whose program is in the image has no folder of its own, and needs none.
        const std::string dir = std::string(kUserEmulatorFolder) + "/" + plan.emulatorId;
        e = viewOf(ctx.sys, dir, ns, kViewFlags, &out->emulatorFd);
        if (e == 0) {
            out->emulatorId = plan.emulatorId;
        } else if (e != ENOENT) {
            return refuse(dir + ": " + strerror(e));
        }
    }

    if (!plan.home.empty()) {
        e = viewOf(ctx.sys, plan.home, ns, viewFlags, &out->homeFd);
        if (e != 0) return refuse(plan.home + ": " + strerror(e));
        out->home = plan.home;
    }

    // /tmp: the user's own, never anybody else's.
    const std::string tmp = std::string(kLaunchTmpRoot) + "/" + std::to_string(plan.uid);
    e = ctx.sys.makeFolder(kLaunchTmpRoot, 0, 0, 0711);
    if (e == 0) e = ctx.sys.makeFolder(tmp, plan.uid, plan.gid, 0700);
    if (e == 0) e = viewOf(ctx.sys, tmp, -1, viewFlags, &out->tmpFd);
    if (e != 0) return refuse(tmp + ": " + strerror(e));
    e = viewOf(ctx.sys, kBusIdFolder, -1, kEmptyFlags, &out->busIdFd);
    if (e == 0) e = ctx.sys.makeFolder(tmp + "/dbus", 0, 0, 0755);
    if (e != 0 && e != ENOENT) return refuse(std::string(kBusIdFolder) + ": " + strerror(e));

    for (const LaunchDrive& d : launchDrives(ctx.mountInfo, plan)) {
        if (plan.coverSystem) out->covered.push_back(d.path);
        PreparedViews::Tree t;
        t.path = d.path;
        // The drives' own flags (core/VolumePolicy.h); the copy has its mount's read-only flag too.
        const unsigned long flags = MS_NOSUID | MS_NODEV | MS_NOEXEC;
        why.clear();
        t.fd = driveView(ctx, plan, d, "/", ns, flags, true, &why);
        if (t.fd < 0) {
            ctx.log("the launch keeps the plain mount of " + d.path + " (" + d.fs + "): " + why);
            continue;
        }
        out->drives.push_back(t);
        if (plan.driveExec.empty() || d.readOnly) continue;
        // Made before the launch, as the first game is translated and played in one. Each part on its own;
        // an exFAT drive may refuse the owner of a folder it did make, so the view decides.
        // Only what is missing is made: makeFolder removes a link or a file under the name, and a link of
        // the user's there (to another folder or drive) would take the saves behind it out of sight.
        std::string rel;
        bool folders = true;
        for (size_t from = 0; folders && from < plan.driveExec.size();) {
            const size_t slash = std::min(plan.driveExec.find('/', from), plan.driveExec.size());
            rel += "/" + plan.driveExec.substr(from, slash - from);
            int at = -1;
            const int found = ctx.sys.openFolder(d.path + rel, &at);
            if (found == 0) {
                ctx.sys.closeFd(at);
            } else if (found == ENOENT) {
                ctx.sys.makeFolder(d.path + rel, kNanoUid, kNanoGid, 0755);
            } else {
                ctx.log("no programs run from " + d.path + "/" + plan.driveExec + ": " + d.path + rel + ": " +
                        strerror(found));
                folders = false;
            }
            from = slash + 1;
        }
        if (!folders) continue;
        LaunchDrive sub = d;
        sub.path = d.path + rel;
        PreparedViews::Tree exec;
        exec.path = sub.path;
        why.clear();
        exec.fd = driveView(ctx, plan, sub, rel, ns, MS_NOSUID | MS_NODEV | kMayExec, false, &why);
        if (exec.fd < 0) {
            ctx.log("no programs run from " + sub.path + ": " + why);
            continue;
        }
        out->execFolders.push_back(exec);
    }
    return out;
}

bool applyLaunchViews(const PreparedViews& v, bool inNamespace, std::string* err) {
    ViewSys& sys = v.sys;
    auto step = [err](int e, const std::string& what) { return e == 0 || fail(err, what + ": " + strerror(e)); };
    if (!inNamespace && !step(sys.newNamespace(), "the launch's mount namespace")) return false;
    for (const PreparedViews::Tree& t : v.views) {
        // Not under the view: an unmount in the session's namespace takes the mount at this place in every
        // other one, and one that lay below the view would leave the view, and its file system, in use.
        // EINVAL: it was unmounted (its card was pulled) since the view was made, and stays so here.
        if (t.mounted) {
            const int gone = sys.detach(t.path);
            if (gone == EINVAL || gone == ENOENT) continue;
            if (!step(gone, t.path + "'s own mount")) return false;
        }
        const int e = t.fd >= 0 ? sys.attach(t.fd, t.path) : sys.mountTmpfs(t.path, kEmptyFlags, kEmptyOptions);
        if (!step(e, t.path)) return false;
    }

    // The config folder: only the names a launched program reads through it (/etc/localtime and /data).
    const std::string config = kConfigFolder;
    if (!step(sys.mountTmpfs(config, kEmptyFlags & ~static_cast<unsigned long>(MS_RDONLY), kCoverOptions), config) ||
        !step(sys.makeLink(v.zone, config + "/localtime"), config + "/localtime") ||
        !step(sys.makeDir(config + "/data"), config + "/data") ||
        !step(sys.makeDir(config + "/data/media"), config + "/data/media") ||
        !step(sys.makeLink(kInternalStorage, config + "/data/media/0"), config + "/data/media/0")) {
        return false;
    }
    if (v.emulatorFd >= 0) {
        const std::string dir = std::string(kUserEmulatorFolder) + "/" + v.emulatorId;
        if (!step(sys.makeDir(kUserEmulatorFolder), kUserEmulatorFolder) || !step(sys.makeDir(dir), dir) ||
            !step(sys.attach(v.emulatorFd, dir), dir)) {
            return false;
        }
    }
    if (v.homeFd >= 0 && (!step(sys.makeDir(v.home), v.home) || !step(sys.attach(v.homeFd, v.home), v.home))) {
        return false;
    }
    if (!step(sys.makeReadOnly(config), config + " read-only")) return false;

    if (!step(sys.attach(v.tmpFd, "/tmp"), "/tmp")) return false;
    if (v.busIdFd >= 0 && !step(sys.attach(v.busIdFd, kBusIdFolder), kBusIdFolder)) return false;

    for (const PreparedViews::Tree& t : v.drives) {
        // The plain mount goes first, so the view hangs at the drive's own mount point and an eject
        // reaches it. EINVAL: the drive was ejected since the view was made, and stays ejected here.
        const int e = sys.detach(t.path);
        if (e == EINVAL || e == ENOENT) continue;
        if (!step(e, t.path + ", its plain mount") || !step(sys.attach(t.fd, t.path), t.path)) return false;
    }
    // Over the drives' views. One whose drive was ejected since has no place to go, and is left.
    for (const PreparedViews::Tree& t : v.execFolders) {
        const int e = sys.attach(t.fd, t.path);
        if (e != ENOENT && !step(e, t.path)) return false;
    }
    for (const std::string& drive : v.covered) {
        if (!step(sys.coverDrive(drive), "the system's files on " + drive)) return false;
    }
    return true;
}

}  // namespace session
}  // namespace thimsy
