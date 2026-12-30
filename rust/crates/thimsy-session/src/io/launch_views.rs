// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Carries out a launch's file views (core/launch_views.rs; ROOT-ORDERS-2), in two halves:
//!
//!   [`prepare_launch_views`], in the session before the fork: makes what is missing of the folders, takes a detached
//!   copy of each (open_tree) with nano's ids mapped to the launch's user (mount_setattr), and the same for every
//!   drive. Folders are opened part by part without following a link, as a game may have left one inside a tree it can
//!   write.
//!
//!   [`apply_launch_views`], in the child after the eMMC jail and before it stops being root: attaches the copies over
//!   their folders in the child's own mount namespace, covers what a launch must not see, and gives it its own /tmp.
//!
//! The copies are private mounts: what the child mounts on them stays in its namespace. The drives, and the ports'
//! image, stay at their own mount points, so an eject in the session's namespace still reaches the launch.
//!
//! A drive's copy also has what is mounted on the drive, and follows it: the cover over the swap file's folder
//! (core/swap_cover.rs) is on it whether it was mounted before the launch or comes during it, and is off it before an
//! eject. A cover the launch did not follow would keep the drive in use for good.
//!
//! The covers over Linux/ and PortMaster's image file (io/drive_covers.rs) are the launch's own instead. The session
//! has none: a rename or a delete of what it covers would fail for everybody in its namespace. It takes them off itself
//! before an eject.
//!
//! A drive that cannot be mapped keeps the mount it has (FAT is open to group library, an ext drive is readable), and
//! the launch goes on. Anything else that fails refuses the launch: it never runs with the config folder in sight, nor
//! as Nano.

use std::cell::RefCell;
use std::ffi::{CStr, CString};
use std::fs::{self, DirBuilder, File, Permissions};
use std::io;
use std::os::fd::{AsFd, AsRawFd, BorrowedFd, OwnedFd};
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::os::unix::fs::{DirBuilderExt, MetadataExt, PermissionsExt, fchown, symlink};
use std::rc::Rc;

use thimsy_base::show;
use thimsy_base::sys::{
    AT_FDCWD, EINVAL, ELOOP, ENOENT, ENOTDIR, O_DIRECTORY, O_NOFOLLOW, O_PATH, O_RDONLY, c_string,
    code, open_at, strerror,
};
use thimsy_base::users::{GID_NANO, UID_NANO};

use super::drive_covers;
use super::idmap::{MountSys, idmap_userns};
use super::sys::{self, MS_BIND, MS_NODEV, MS_NOEXEC, MS_NOSUID, MS_NOSYMFOLLOW, MS_RDONLY};
use crate::core::launch_views::{
    BUS_ID_FOLDER, CONFIG_FOLDER, INTERNAL_STORAGE, LAUNCH_TMP_ROOT, LaunchDrive, LaunchViewPlan,
    USER_EMULATOR_FOLDER, ViewAccess, id_map_text, launch_drives, launch_zone_target,
};
use crate::core::volume_policy::MountInfo;

const NANO: (u32, u32) = (UID_NANO, GID_NANO);

const VIEW_FLAGS: u64 = MS_NOSUID | MS_NODEV;
const EMPTY_FLAGS: u64 = MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC;
const EMPTY_OPTIONS: &str = "size=4k,nr_inodes=4,mode=0555";
/// The config folder's cover: a few folders and links, all root's.
const COVER_OPTIONS: &str = "size=64k,nr_inodes=32,mode=0755";

/// The system calls beyond [`MountSys`]'s.
pub trait ViewSys {
    // ---- Before the fork ----
    /// The folder at `path`, opened from / part by part, following no link (O_PATH).
    fn open_folder(&self, path: &[u8]) -> io::Result<OwnedFd>;
    /// The folder at `path` when it is missing, `owner`'s with this mode; its parents must be there and are walked like
    /// open_folder's. Something else under its name (a link, a file) is removed first. A folder that is there is left
    /// as it is.
    fn make_folder(&self, path: &[u8], owner: (u32, u32), mode: u32) -> io::Result<()>;
    /// The folder at `path` (walked like open_folder's) and what is in it become `owner`'s: a link itself, never what
    /// it names; nothing on another file system, and no file that has a second name, which may be anywhere. The folder
    /// comes last, so one that was cut short is still not theirs and is done again.
    fn give_folder(&self, path: &[u8], owner: (u32, u32)) -> io::Result<()>;
    /// A detached copy of the mount at the folder; `with_mounts`: and of the mounts below it.
    fn clone_tree(&self, folder: BorrowedFd, with_mounts: bool) -> io::Result<OwnedFd>;
    /// The copy's settings, in one call: a private mount, or with `follow` one that gets what is mounted on and
    /// unmounted from the original later (a slave), these MS_NOSUID, MS_NODEV, MS_NOEXEC and MS_RDONLY, links followed
    /// again, and the ids mapped by the user namespace, if any.
    fn set_tree(
        &self,
        tree: BorrowedFd,
        userns: Option<BorrowedFd>,
        flags: u64,
        follow: bool,
    ) -> io::Result<()>;
    /// A link's target.
    fn read_link(&self, path: &[u8]) -> io::Result<Vec<u8>>;
    // ---- In the child ----
    /// A mount namespace of its own with every mount a slave of the session's.
    fn new_namespace(&self) -> io::Result<()>;
    /// Attaches a copy at `path` (walked like open_folder's).
    fn attach(&self, tree: BorrowedFd, path: &[u8]) -> io::Result<()>;
    fn mount_tmpfs(&self, path: &[u8], flags: u64, options: &str) -> io::Result<()>;
    /// The mount at `path` read-only, nosuid, nodev and noexec from now on.
    fn make_read_only(&self, path: &[u8]) -> io::Result<()>;
    fn make_dir(&self, path: &[u8]) -> io::Result<()>;
    fn make_link(&self, target: &[u8], path: &[u8]) -> io::Result<()>;
    /// Off its place at once (MNT_DETACH), no link followed.
    fn detach(&self, path: &[u8]) -> io::Result<()>;
    /// drive_covers.rs, for the drive mounted at `path`.
    fn cover_drive(&self, path: &[u8]) -> io::Result<()>;
}

pub struct RealViewSys;

const WALK: i32 = O_PATH | O_DIRECTORY | O_NOFOLLOW;
const FOLDER: i32 = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
/// Folders in folders that give_folder enters; each holds descriptors.
const MAX_GIVE_DEPTH: u32 = 32;

fn errno(code: i32) -> io::Error {
    io::Error::from_raw_os_error(code)
}

/// The folder that holds the path's last part, and that part (None for "/").
fn open_parent(path: &[u8]) -> io::Result<(OwnedFd, Option<CString>)> {
    let rest = path.strip_prefix(b"/").ok_or(errno(EINVAL))?;
    let mut at = open_at(AT_FDCWD, c"/", WALK)?;
    let mut last: Option<CString> = None;
    for part in rest.split_inclusive(|c| *c == b'/') {
        let part = part.strip_suffix(b"/").unwrap_or(part);
        if matches!(part, b"" | b"." | b"..") {
            return Err(errno(EINVAL));
        }
        if let Some(folder) = &last {
            at = open_at(at.as_raw_fd(), folder, WALK)?;
        }
        last = Some(c_string(part)?);
    }
    Ok((at, last))
}

/// The same for a path that is not "/".
fn open_place(path: &[u8]) -> io::Result<(File, CString)> {
    let (parent, last) = open_parent(path)?;
    Ok((parent.into(), last.ok_or(errno(ENOENT))?))
}

fn open_in(folder: &File, name: &CStr, flags: i32) -> io::Result<File> {
    open_at(folder.as_raw_fd(), name, flags).map(File::from)
}

/// What is in the folder, for give_folder; the folder itself stays the caller's to give. Each name is opened first and
/// given by its descriptor, so a name swapped meanwhile changes nothing. The rest is given when one fails; the first
/// error comes back.
fn give_contents(folder: &File, device: u64, owner: (u32, u32), depth: u32) -> io::Result<()> {
    if depth == 0 {
        return Err(errno(ELOOP));
    }
    let names = fs::read_dir(format!("/proc/self/fd/{}", folder.as_raw_fd()))?;
    let mut first = Ok(());
    for entry in names {
        let given = entry
            .and_then(|e| c_string(e.file_name().as_bytes()))
            .and_then(|name| give_name(folder, &name, device, owner, depth));
        // One that is not there any more was deleted meanwhile.
        if first.is_ok() && !matches!(&given, Err(e) if code(e) == ENOENT) {
            first = given;
        }
    }
    first
}

fn give_name(
    folder: &File,
    name: &CStr,
    device: u64,
    owner: (u32, u32),
    depth: u32,
) -> io::Result<()> {
    let file = open_in(folder, name, O_PATH | O_NOFOLLOW)?;
    let about = file.metadata()?;
    if about.dev() != device || !(about.is_dir() || about.nlink() == 1) {
        return Ok(());
    }
    if about.is_dir() {
        give_contents(&file, device, owner, depth - 1)?;
    }
    sys::give_open(file.as_fd(), owner)
}

/// A path to what a descriptor has open, for mount(2).
fn fd_path(fd: &OwnedFd) -> Vec<u8> {
    format!("/proc/self/fd/{}", fd.as_raw_fd()).into_bytes()
}

impl ViewSys for RealViewSys {
    fn open_folder(&self, path: &[u8]) -> io::Result<OwnedFd> {
        match open_parent(path)? {
            (root, None) => Ok(root),
            (parent, Some(last)) => open_at(parent.as_raw_fd(), &last, WALK),
        }
    }

    fn make_folder(&self, path: &[u8], owner: (u32, u32), mode: u32) -> io::Result<()> {
        let (parent, last) = open_place(path)?;
        if let Ok(there) = open_in(&parent, &last, O_PATH | O_NOFOLLOW) {
            if there.metadata()?.is_dir() {
                return Ok(());
            }
            sys::remove_in(&parent, &last, false)?;
        }
        // 0700 and root's until it is given away, on its own descriptor.
        sys::make_dir_in(parent.as_fd(), &last, 0o700)?;
        let folder = open_in(&parent, &last, FOLDER)?;
        fchown(&folder, Some(owner.0), Some(owner.1))?;
        folder.set_permissions(Permissions::from_mode(mode))
    }

    fn give_folder(&self, path: &[u8], owner: (u32, u32)) -> io::Result<()> {
        let (parent, last) = open_place(path)?;
        let folder = open_in(&parent, &last, FOLDER)?;
        give_contents(&folder, folder.metadata()?.dev(), owner, MAX_GIVE_DEPTH)?;
        fchown(&folder, Some(owner.0), Some(owner.1))
    }

    fn clone_tree(&self, folder: BorrowedFd, with_mounts: bool) -> io::Result<OwnedFd> {
        sys::copy_of_open_mount(folder, with_mounts)
    }

    fn set_tree(
        &self,
        tree: BorrowedFd,
        userns: Option<BorrowedFd>,
        flags: u64,
        follow: bool,
    ) -> io::Result<()> {
        let (set, clear) = view_marks(flags);
        sys::set_mount(tree, userns, set, clear, follow)
    }

    fn read_link(&self, path: &[u8]) -> io::Result<Vec<u8>> {
        Ok(fs::read_link(thimsy_base::path(path))?
            .into_os_string()
            .into_vec())
    }

    fn new_namespace(&self) -> io::Result<()> {
        sys::own_mount_namespace()?;
        sys::mount_at(b"", b"/", "", sys::MS_REC | sys::MS_SLAVE, "")
    }

    fn attach(&self, tree: BorrowedFd, path: &[u8]) -> io::Result<()> {
        sys::attach_over(tree, self.open_folder(path)?.as_fd())
    }

    fn mount_tmpfs(&self, path: &[u8], flags: u64, options: &str) -> io::Result<()> {
        let at = self.open_folder(path)?;
        sys::mount_at(b"tmpfs", &fd_path(&at), "tmpfs", flags, options)
    }

    fn make_read_only(&self, path: &[u8]) -> io::Result<()> {
        let at = self.open_folder(path)?;
        let flags = sys::MS_REMOUNT | MS_BIND | EMPTY_FLAGS;
        sys::mount_at(b"", &fd_path(&at), "", flags, "")
    }

    fn make_dir(&self, path: &[u8]) -> io::Result<()> {
        let path = thimsy_base::path(path);
        DirBuilder::new().mode(0o755).create(path)?;
        fs::set_permissions(path, Permissions::from_mode(0o755)) // whatever the umask is
    }

    fn make_link(&self, target: &[u8], path: &[u8]) -> io::Result<()> {
        symlink(thimsy_base::path(target), thimsy_base::path(path))
    }

    fn detach(&self, path: &[u8]) -> io::Result<()> {
        sys::unmount_no_follow(path, true)
    }

    fn cover_drive(&self, path: &[u8]) -> io::Result<()> {
        drive_covers::cover_drive(path)
    }
}

/// What mount_setattr puts on a copied view and what it takes off it, for these mount flags. A copy has the marks of
/// the mount it is made of, and its drive's nosymfollow has to go for a launch, whose saves are links; a USB slot's
/// flags ask for it (ROOT-ORDERS-2).
pub fn view_marks(flags: u64) -> (u64, u64) {
    let marks = [
        (MS_RDONLY, sys::MOUNT_ATTR_RDONLY),
        (MS_NOSUID, sys::MOUNT_ATTR_NOSUID),
        (MS_NODEV, sys::MOUNT_ATTR_NODEV),
        (MS_NOEXEC, sys::MOUNT_ATTR_NOEXEC),
        (MS_NOSYMFOLLOW, sys::MOUNT_ATTR_NOSYMFOLLOW),
    ];
    let set = marks.into_iter().filter(|(flag, _)| flags & flag != 0);
    let set = set.fold(0, |all, (_, mark)| all | mark);
    (set, sys::MOUNT_ATTR_NOSYMFOLLOW & !set)
}

/// A copy of the folder at `path` for the launch. Without `userns` its ids are as they are. `drive`: with the mounts on
/// it, those to come too.
fn view_of(
    sys: &dyn ViewSys,
    path: &[u8],
    userns: Option<BorrowedFd>,
    flags: u64,
    drive: bool,
) -> io::Result<OwnedFd> {
    let folder = sys.open_folder(path)?;
    // A copy left detached goes with its last descriptor.
    let tree = sys.clone_tree(folder.as_fd(), drive)?;
    drop(folder);
    sys.set_tree(tree.as_fd(), userns, flags, drive)?;
    Ok(tree)
}

/// Mounts the folder's file system at `to` as well, with these flags and what is mounted on it now and later (a drive
/// with the swap folder's cover, for a USB slot). What is unmounted at `to` leaves the original alone.
pub fn bind_following(sys: &dyn ViewSys, from: &[u8], to: &[u8], flags: u64) -> io::Result<()> {
    let tree = view_of(sys, from, None, flags, true)?;
    sys.attach(tree.as_fd(), to)
}

/// The user namespaces the views map ids with. The one for nano's files is made at a user's first launch and kept, so
/// later launches cost no fork; the one for another owner's drive is made for each launch.
#[derive(Default)]
pub struct ViewNamespaces {
    /// By the launch's uid
    kept: RefCell<Vec<(u32, Rc<OwnedFd>)>>,
}

impl ViewNamespaces {
    fn for_nano(
        &self,
        mounts: &dyn MountSys,
        plan: &LaunchViewPlan,
    ) -> Result<Rc<OwnedFd>, String> {
        let mut kept = self.kept.borrow_mut();
        if let Some((_, namespace)) = kept.iter().find(|(uid, _)| *uid == plan.uid) {
            return Ok(Rc::clone(namespace));
        }
        let made = Rc::new(for_owner(mounts, plan, NANO)?);
        kept.push((plan.uid, Rc::clone(&made)));
        Ok(made)
    }
}

fn for_owner(
    mounts: &dyn MountSys,
    plan: &LaunchViewPlan,
    (uid, gid): (u32, u32),
) -> Result<OwnedFd, String> {
    let (uids, gids) = (plan.uid_map(uid), plan.gid_map(gid));
    idmap_userns(mounts, &id_map_text(&uids), &id_map_text(&gids))
}

/// A view that [`prepare_launch_views`] made. The copies are close-on-exec, and the session drops its own once the
/// child has been forked.
#[derive(Debug)]
pub struct PreparedView {
    pub path: Vec<u8>,
    /// None: hidden, an empty folder goes there.
    pub tree: Option<OwnedFd>,
    /// A file system of its own is mounted there (the ports' image): the view takes its place, as a drive's does.
    pub mounted: bool,
}

#[derive(Debug)]
pub struct PreparedViews {
    /// In order
    pub views: Vec<PreparedView>,
    /// The user definition's own folder
    pub emulator: Option<(Vec<u8>, OwnedFd)>,
    /// The plan's home
    pub home: Option<(&'static str, OwnedFd)>,
    /// The time zone link's target
    pub zone: Vec<u8>,
    /// The user's /tmp
    pub tmp: OwnedFd,
    /// /tmp/dbus; None when the image runs no bus
    pub bus_id: Option<OwnedFd>,
    pub drives: Vec<(Vec<u8>, OwnedFd)>,
    /// The drives that get the covers of the system's own (drive_covers.rs)
    pub covered: Vec<Vec<u8>>,
}

pub struct ViewContext<'a> {
    pub sys: &'a dyn ViewSys,
    pub mounts: &'a dyn MountSys,
    pub namespaces: &'a ViewNamespaces,
    /// /proc/self/mountinfo, read for this launch
    pub mount_info: &'a [MountInfo<'a>],
    /// The session's private staging point (io/idmap.rs step 0)
    pub stage_root: &'a [u8],
    pub log: &'a dyn Fn(&str),
}

fn why(error: &io::Error) -> String {
    strerror(code(error))
}

/// An error when the launch must be refused.
pub fn prepare_launch_views(
    ctx: &ViewContext,
    plan: &LaunchViewPlan,
) -> Result<PreparedViews, String> {
    ctx.prepare(plan)
        .map_err(|why| format!("the folders could not be prepared: {why}"))
}

/// "<path>: <why>", for the step that refuses a launch.
fn at(path: &[u8]) -> impl Fn(io::Error) -> String {
    move |error| format!("{}: {}", show(path), why(&error))
}

impl ViewContext<'_> {
    fn prepare(&self, plan: &LaunchViewPlan) -> Result<PreparedViews, String> {
        let nano = self.namespaces.for_nano(self.mounts, plan)?;
        let nano = Some(nano.as_fd());
        let sys = self.sys;
        let view_flags = VIEW_FLAGS | if plan.noexec { MS_NOEXEC } else { 0 };

        let mut views = Vec::new();
        for view in &plan.views {
            let path = view.path.as_bytes();
            sys.make_folder(path, NANO, view.make_mode)
                .map_err(at(path))?;
            let flags = match view.access {
                ViewAccess::ReadWrite => Some(view_flags),
                ViewAccess::ReadOnly => Some(view_flags | MS_RDONLY),
                ViewAccess::Hidden => None,
            };
            let tree = flags.map(|flags| view_of(sys, path, nano, flags, false));
            views.push(PreparedView {
                path: path.to_vec(),
                tree: tree.transpose().map_err(at(path))?,
                mounted: self.mount_info.iter().any(|m| m.mount_point == path),
            });
        }
        if let Some(home) = &plan.emulator_home {
            views.extend(self.emulator_home(home, nano, view_flags)?);
        }

        // The config folder's cover. It must have a place to go.
        let config = CONFIG_FOLDER.as_bytes();
        sys.open_folder(config).map_err(at(config))?;
        let zone = sys.read_link(&[config, b"/localtime"].concat());
        let zone = launch_zone_target(&zone.unwrap_or_default()).to_vec();
        let mut emulator = None;
        if let Some(id) = &plan.emulator_id {
            // A definition whose program is in the image has no folder of its own, and needs none.
            let dir = [USER_EMULATOR_FOLDER.as_bytes(), b"/", id].concat();
            emulator = match view_of(sys, &dir, nano, VIEW_FLAGS, false) {
                Err(e) if code(&e) == ENOENT => None,
                tree => Some((dir.clone(), tree.map_err(at(&dir))?)),
            };
        }
        let mut home = None;
        if let Some(dir) = plan.home {
            let tree = view_of(sys, dir.as_bytes(), nano, view_flags, false);
            home = Some((dir, tree.map_err(at(dir.as_bytes()))?));
        }

        // /tmp: the user's own, never anybody else's.
        let tmp_dir = format!("{LAUNCH_TMP_ROOT}/{}", plan.uid).into_bytes();
        let tmp = sys
            .make_folder(LAUNCH_TMP_ROOT.as_bytes(), (0, 0), 0o711)
            .and_then(|()| sys.make_folder(&tmp_dir, (plan.uid, plan.gid), 0o700))
            .and_then(|()| view_of(sys, &tmp_dir, None, view_flags, false))
            .map_err(at(&tmp_dir))?;
        let bus = BUS_ID_FOLDER.as_bytes();
        let bus_id = match view_of(sys, bus, None, EMPTY_FLAGS, false) {
            Err(e) if code(&e) == ENOENT => None,
            tree => {
                let tree = tree.map_err(at(bus))?;
                match sys.make_folder(&[&tmp_dir[..], b"/dbus"].concat(), (0, 0), 0o755) {
                    Err(e) if code(&e) != ENOENT => return Err(at(bus)(e)),
                    _ => Some(tree),
                }
            }
        };

        let (mut drives, mut covered) = (Vec::new(), Vec::new());
        for drive in launch_drives(self.mount_info, plan) {
            if plan.cover_system {
                covered.push(drive.path.to_vec());
            }
            match self.drive(plan, &drive, nano) {
                Ok(tree) => drives.push((drive.path.to_vec(), tree)),
                Err(why) => (self.log)(&format!(
                    "the launch keeps the plain mount of {} ({}): {why}",
                    show(drive.path),
                    show(drive.fs)
                )),
            }
        }
        Ok(PreparedViews {
            views,
            emulator,
            home,
            zone,
            tmp,
            bus_id,
            drives,
            covered,
        })
    }

    /// The settings folder of the user's own definition: its view, unless the plain folder has to do.
    fn emulator_home(
        &self,
        dir: &[u8],
        nano: Option<BorrowedFd>,
        flags: u64,
    ) -> Result<Option<PreparedView>, String> {
        let name = show(dir);
        let view = || view_of(self.sys, dir, nano, flags, false);
        let tree = match view() {
            Err(e) if code(&e) == ENOENT => {
                self.sys.make_folder(dir, NANO, 0o755).and_then(|()| view())
            }
            tree => tree,
        };
        let tree = match tree {
            // A link of the user's, to a drive say. make_folder would remove it, and the saves behind it would seem
            // gone: it stays, and the program follows it as it is.
            Err(e) if matches!(code(&e), ELOOP | ENOTDIR) => {
                (self.log)(&format!(
                    "{name} is a link or a file: the launch has no view of its own there"
                ));
                return Ok(None);
            }
            tree => tree.map_err(at(dir))?,
        };
        // Made over SSH it is root's, and may have been opened to the game since (chown, chmod). The view maps nano's
        // ids alone, and the kernel lets nobody write a file whose owner is not mapped.
        let given = self.mounts.owner_of(dir).and_then(|owner| {
            if owner != NANO {
                self.sys.give_folder(dir, NANO)?;
                let (uid, gid) = owner;
                (self.log)(&format!(
                    "{name} was {uid}:{gid}'s: given to nano with what is in it, so the program can write there"
                ));
            }
            Ok(())
        });
        if let Err(e) = given {
            // The plain mount lets the program do there what the folder's own mode does.
            (self.log)(&format!(
                "{name} could not be given to nano ({}): the program may not be able to save there; run chown -R nano:nano {name}",
                why(&e)
            ));
            return Ok(None);
        }
        Ok(Some(PreparedView {
            path: dir.to_vec(),
            tree: Some(tree),
            mounted: false,
        }))
    }

    /// A drive's view, with the drives' own flags (core/volume_policy.rs); the copy has its mount's read-only flag too.
    fn drive(
        &self,
        plan: &LaunchViewPlan,
        drive: &LaunchDrive,
        nano: Option<BorrowedFd>,
    ) -> Result<OwnedFd, String> {
        const FLAGS: u64 = MS_NOSUID | MS_NODEV | MS_NOEXEC;
        if drive.mapped {
            return self.remapped_drive(plan, drive, FLAGS);
        }
        // An ext drive of nano's own may have another group (a PC user's 1000:100): the map names it beside nano's, as
        // a file whose group is not in the map cannot be written.
        let mut own = None;
        if drive.fs.starts_with(b"ext")
            && let Ok(owner @ (UID_NANO, gid)) = self.mounts.owner_of(drive.path)
            && gid != GID_NANO
        {
            match for_owner(self.mounts, plan, owner) {
                Ok(namespace) => own = Some(namespace),
                Err(why) => (self.log)(&format!(
                    "{}'s group is not mapped: {why}",
                    show(drive.path)
                )),
            }
        }
        let userns = own.as_ref().map(AsFd::as_fd).or(nano);
        view_of(self.sys, drive.path, userns, FLAGS, true).map_err(|e| why(&e))
    }

    /// The view of an ext drive the session mounted idmapped: the device again, at the private staging point, whose ids
    /// are the drive's own.
    fn remapped_drive(
        &self,
        plan: &LaunchViewPlan,
        drive: &LaunchDrive,
        flags: u64,
    ) -> Result<OwnedFd, String> {
        let mut mounts = self.mount_info.iter();
        if !mounts.any(|m| m.mount_point == self.stage_root) {
            return Err("no private staging point".into());
        }
        let device = drive.device.rsplit(|c| *c == b'/').next();
        let stage = [self.stage_root, b"/view-", device.unwrap_or_default()].concat();
        let failed = |what: &str, e: io::Error| format!("{what}: {}", why(&e));
        self.mounts
            .make_dir(&stage)
            .map_err(|e| failed(&format!("make {}", show(&stage)), e))?;
        let read_only = if drive.read_only { MS_RDONLY } else { 0 };
        self.mounts
            .mount(drive.device, &stage, &show(drive.fs), flags | read_only, "")
            .map_err(|e| failed("second mount", e))?;
        let owner = self.mounts.owner_of(&stage);
        let view = owner
            .map_err(|e| failed("its owner", e))
            .and_then(|owner| for_owner(self.mounts, plan, owner))
            .and_then(|namespace| {
                view_of(self.sys, &stage, Some(namespace.as_fd()), flags, false)
                    .map_err(|e| failed("its view", e))
            });
        // The file system stays mounted through the copy.
        let _ = self.mounts.unmount(&stage, true);
        view
    }
}

/// In the child, as root. `in_namespace`: the eMMC jail made the child's mount namespace already. On an error the
/// caller must not start the program.
pub fn apply_launch_views(
    sys: &dyn ViewSys,
    prepared: &PreparedViews,
    in_namespace: bool,
) -> Result<(), String> {
    if !in_namespace {
        sys.new_namespace()
            .map_err(at(b"the launch's mount namespace"))?;
    }
    for view in &prepared.views {
        let path = &view.path[..];
        // Not under the view: an unmount in the session's namespace takes the mount at this place in every other one,
        // and one that lay below the view would leave the view, and its file system, in use.
        if view.mounted && !take_off(sys, path, "'s own mount")? {
            continue;
        }
        match &view.tree {
            Some(tree) => sys.attach(tree.as_fd(), path),
            None => sys.mount_tmpfs(path, EMPTY_FLAGS, EMPTY_OPTIONS),
        }
        .map_err(at(path))?;
    }

    // The config folder: only the names a launched program reads through it (/etc/localtime and /data).
    let config = CONFIG_FOLDER.as_bytes();
    let inside = |name: &str| [config, name.as_bytes()].concat();
    let make_dir = |path: &[u8]| sys.make_dir(path).map_err(at(path));
    let make_link = |target: &[u8], path: &[u8]| sys.make_link(target, path).map_err(at(path));
    let attach = |tree: &OwnedFd, path: &[u8]| sys.attach(tree.as_fd(), path).map_err(at(path));
    sys.mount_tmpfs(config, EMPTY_FLAGS & !MS_RDONLY, COVER_OPTIONS)
        .map_err(at(config))?;
    make_link(&prepared.zone, &inside("/localtime"))?;
    make_dir(&inside("/data"))?;
    make_dir(&inside("/data/media"))?;
    make_link(INTERNAL_STORAGE.as_bytes(), &inside("/data/media/0"))?;
    if let Some((dir, tree)) = &prepared.emulator {
        make_dir(USER_EMULATOR_FOLDER.as_bytes())?;
        make_dir(dir)?;
        attach(tree, dir)?;
    }
    if let Some((dir, tree)) = &prepared.home {
        make_dir(dir.as_bytes())?;
        attach(tree, dir.as_bytes())?;
    }
    sys.make_read_only(config)
        .map_err(at(&inside(" read-only")))?;

    attach(&prepared.tmp, b"/tmp")?;
    if let Some(tree) = &prepared.bus_id {
        attach(tree, BUS_ID_FOLDER.as_bytes())?;
    }

    for (path, tree) in &prepared.drives {
        // The plain mount goes first, so the view hangs at the drive's own mount point and an eject reaches it.
        if take_off(sys, path, ", its plain mount")? {
            attach(tree, path)?;
        }
    }
    // Last: over the drive as the launch has it.
    for drive in &prepared.covered {
        let what = [b"the system's files on ", &drive[..]].concat();
        sys.cover_drive(drive).map_err(at(&what))?;
    }
    Ok(())
}

/// Takes the mount at a place off it, for the view that goes there. False: it was unmounted since the view was made (a
/// card pulled, a drive ejected), and stays so here.
fn take_off(sys: &dyn ViewSys, path: &[u8], what: &str) -> Result<bool, String> {
    match sys.detach(path) {
        Ok(()) => Ok(true),
        Err(e) if matches!(code(&e), EINVAL | ENOENT) => Ok(false),
        Err(e) => Err(at(&[path, what.as_bytes()].concat())(e)),
    }
}
