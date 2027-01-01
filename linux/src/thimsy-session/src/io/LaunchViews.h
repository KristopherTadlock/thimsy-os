// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Carries out a launch's file views (core/LaunchViews.h; ROOT-ORDERS-2), in two halves:
//
//   prepareLaunchViews, in the session before the fork: makes what is missing of the folders, takes a
//   detached copy of each (open_tree) with nano's ids mapped to the launch's user (mount_setattr), and
//   the same for every drive. Folders are opened part by part without following a link, as a game may
//   have left one inside a tree it can write.
//
//   applyLaunchViews, in the child after the eMMC jail and before it stops being root: attaches the
//   copies over their folders in the child's own mount namespace, covers what a launch must not see,
//   and gives it its own /tmp.
//
// The copies are private mounts: what the child mounts on them stays in its namespace. The drives, and
// the ports' folder of one, stay at their own mount points, so an eject in the session's namespace still
// reaches the launch.
//
// A drive's copy also has what is mounted on the drive, and follows it: the cover over the swap file's
// folder (core/SwapCover.h) is on it whether it was mounted before the launch or comes during it, and is
// off it before an eject. A cover the launch did not follow would keep the drive in use for good.
//
// The covers over Linux/ and PortMaster's image file (io/DriveCovers.h) are the launch's own instead. The
// session has none: a rename or a delete of what it covers would fail for everybody in its namespace. It takes
// them off itself before an eject.
//
// A drive that cannot be mapped keeps the mount it has (FAT is open to group library, an ext drive is
// readable), and the launch goes on. Anything else that fails refuses the launch: it never runs with
// the config folder in sight, nor as Nano.
#pragma once

#include <sys/types.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/LaunchViews.h"
#include "io/Idmap.h"

namespace thimsy {
namespace session {

// The system calls beyond MountSys's. Each int result is 0 or an errno value.
class ViewSys {
 public:
    virtual ~ViewSys() = default;
    // ---- Before the fork ----
    // The folder at path, opened from / part by part, following no link (O_PATH).
    virtual int openFolder(const std::string& path, int* fd) = 0;
    // The folder at path when it is missing, uid:gid's with this mode; its parents must be there and are
    // walked like openFolder's. Something else under its name (a link, a file) is removed first. A
    // folder that is there is left as it is.
    virtual int makeFolder(const std::string& path, unsigned uid, unsigned gid, mode_t mode) = 0;
    // The folder at path (walked like openFolder's) and what is in it become uid:gid's: a link itself,
    // never what it names; nothing on another file system, and no file that has a second name, which may
    // be anywhere. The folder comes last, so one that was cut short is still not theirs and is done again.
    virtual int giveFolder(const std::string& path, unsigned uid, unsigned gid) = 0;
    // A detached copy of the mount at the folder; withMounts: and of the mounts below it.
    virtual int cloneTree(int folderFd, bool withMounts, int* treeFd) = 0;
    // The copy's settings, in one call: a private mount, or with follow one that gets what is mounted on
    // and unmounted from the original later (a slave), these MS_NOSUID, MS_NODEV, MS_NOEXEC, MS_RDONLY
    // and kMayExec, links followed again, and the ids mapped by the user namespace (nsFd < 0: not mapped).
    virtual int setTree(int treeFd, int nsFd, unsigned long flags, bool follow) = 0;
    // A link's target.
    virtual int readLink(const std::string& path, std::string* target) = 0;
    virtual void closeFd(int fd) = 0;
    // ---- In the child ----
    // A mount namespace of its own with every mount a slave of the session's.
    virtual int newNamespace() = 0;
    // Attaches a copy at path (walked like openFolder's).
    virtual int attach(int treeFd, const std::string& path) = 0;
    virtual int mountTmpfs(const std::string& path, unsigned long flags, const std::string& options) = 0;
    // The mount at path read-only, nosuid, nodev and noexec from now on.
    virtual int makeReadOnly(const std::string& path) = 0;
    virtual int makeDir(const std::string& path) = 0;
    virtual int makeLink(const std::string& target, const std::string& path) = 0;
    // umount2(path, MNT_DETACH), no link followed.
    virtual int detach(const std::string& path) = 0;
    // io/DriveCovers.h, for the drive mounted at path.
    virtual int coverDrive(const std::string& path) = 0;
};

ViewSys& realViewSys();

// Beside the MS_ flags of a view: programs run from it though the mount it is copied from says noexec. A bit
// mount(2) has no use for; no mount call gets it.
constexpr unsigned long kMayExec = 1ul << 31;

// What mount_setattr puts on a copied view and takes off it for these mount flags. A copy has the marks of the
// mount it is made of, and its drive's nosymfollow has to go for a launch, whose saves are links; a USB slot's
// flags ask for it (ROOT-ORDERS-2). Its noexec stays, but with kMayExec.
void viewMarks(unsigned long flags, uint64_t* set, uint64_t* clear);

// Mounts the folder's file system at `to` as well, with these flags and what is mounted on it now and
// later (a drive with the swap folder's cover, for a USB slot). What is unmounted at `to` leaves the
// original alone. 0 or an errno value.
int bindFollowing(ViewSys& sys, const std::string& from, const std::string& to, unsigned long flags);

// The user namespaces the views map ids with. The one for nano's files is made at a user's first launch
// and kept, so later launches cost no fork; the one for another owner's drive is made for each launch.
class ViewNamespaces {
 public:
    explicit ViewNamespaces(MountSys& mounts) : mounts_(mounts) {}
    ~ViewNamespaces();
    ViewNamespaces(const ViewNamespaces&) = delete;
    ViewNamespaces& operator=(const ViewNamespaces&) = delete;
    // For files of nano's; the descriptor stays this object's.
    bool forNano(const LaunchViewPlan& plan, int* fd, std::string* err);
    // For files of another owner's; the descriptor is the caller's to close.
    bool forOwner(const LaunchViewPlan& plan, unsigned uid, unsigned gid, int* fd, std::string* err);

 private:
    struct Kept {
        uid_t uid;
        int fd;
    };
    MountSys& mounts_;
    std::vector<Kept> kept_;
};

// What prepareLaunchViews made: the descriptors go when this goes (they are close-on-exec, and the
// session drops its copy once the child has been forked).
class PreparedViews {
 public:
    struct Tree {
        std::string path;
        int fd = -1;        // -1: hidden, an empty folder goes there
        // Something is mounted there (a drive's folder, for the ports): the view takes its place, as a
        // drive's does.
        bool mounted = false;
    };
    explicit PreparedViews(ViewSys& sys) : sys(sys) {}
    ~PreparedViews();
    PreparedViews(const PreparedViews&) = delete;
    PreparedViews& operator=(const PreparedViews&) = delete;

    ViewSys& sys;
    std::vector<Tree> views;        // in order
    int emulatorFd = -1;            // the user definition's own folder; -1 for none
    std::string emulatorId;
    int homeFd = -1;                // the plan's home; -1 for none
    std::string home;
    std::string zone;               // the time zone link's target
    int tmpFd = -1;                 // the user's /tmp
    int busIdFd = -1;               // /tmp/dbus; -1 when the image runs no bus
    std::vector<Tree> drives;
    // LaunchViewPlan::driveExec on each writable drive, shown over the drive's view.
    std::vector<Tree> execFolders;
    std::vector<std::string> covered;   // drives that get the covers of the system's own (io/DriveCovers.h)
};

struct ViewContext {
    ViewSys& sys;
    MountSys& mounts;
    ViewNamespaces& namespaces;
    std::vector<MountInfo> mountInfo;   // /proc/self/mountinfo, read for this launch
    std::string stageRoot;              // the session's private staging point (io/Idmap.h step 0)
    std::function<void(const std::string&)> log;
};

// nullptr with *err when the launch must be refused.
std::shared_ptr<PreparedViews> prepareLaunchViews(const ViewContext& ctx, const LaunchViewPlan& plan,
                                                  std::string* err);

// In the child, as root. inNamespace: the eMMC jail made the child's mount namespace already. False with
// *err: the caller must not start the program.
bool applyLaunchViews(const PreparedViews& views, bool inNamespace, std::string* err);

}  // namespace session
}  // namespace thimsy
