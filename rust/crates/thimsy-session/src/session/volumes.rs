// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Drives: the block devices described for the volume manager (core/volume_policy.rs) and its actions run, each check
//! and mount, and what the session writes of them for Nano.

use std::cell::{Cell, RefCell};
use std::collections::BTreeMap;
use std::io::{PipeReader, Read, Write};
use std::os::unix::fs::symlink;
use std::rc::Rc;
use std::time::Duration;

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::process::{SIGKILL, SIGTERM, Status, send_signal};
use thimsy_base::sys::{code, strerror};
use thimsy_base::uevent::Uevent;
use thimsy_base::{path, show};

use super::children::{Child, End};
use super::{LOG_DIR, Options, Session, TOOLS_LOG, last_name, remove_file};
use crate::core::bytes::contains;
use crate::core::module::SpawnSpec;
use crate::core::ports_image::PORTS_DIR;
use crate::core::volume_policy::{
    CheckEnd, FsType, Mounted, NotTaken, Ownership, ReadOnlyWhy, STILL_HELD, Table, VolAction,
    VolState, VolumeManager, classify, kept_read_only_text, parse_mount_info,
    superblock_read_only_at, superblock_takes_no_writes,
};
use crate::io::blkid::{
    DeviceHold, device_hold, probe_fs_file, read_part_table_file, windows_hibernated,
};
use crate::io::idmap::{NanoAccess, PRIVATE_STAGE_DIR, RealMountSys};
use crate::io::mounter::{CommandMounter, Mounter, SyscallMounter, set_immutable};
use crate::io::proc::{run_wait, stdout_to};
use crate::io::sys;
use crate::io::sysfs::{Sysfs, parse_int, text};

pub(super) const PERSIST_FILE: &str = "/storage/.config/thimsy/persist.props";
/// The ext2/3/4 drives the user chose to keep read-only, one id per line (W8-IDMAP-15): a file in a folder.
pub(super) const KEEP_READ_ONLY_DIR: &str = "/storage/.config/thimsy";
pub(super) const KEEP_READ_ONLY_NAME: &str = "keep-read-only";
pub(super) const KEEP_READ_ONLY_MAX: usize = 64 * 1024;
/// <dev>.pid of every running check, so a respawned session can stop what an earlier one left
pub(super) const FSCK_DIR: &str = "/run/thimsy/session/fsck";
const VOLUMES_JSON: &str = "/run/thimsy/volumes.json";
pub(super) const MEDIA_RW_DIR: &str = "/run/thimsy/media_rw";
const KEY_VOLUMES_SERIAL: &str = "sys.thimsy.volumes.serial";
const MOUNT_INFO: &str = "/proc/self/mountinfo";

/// A running check of a drive
struct Check {
    pid: i32,
    pid_file: Vec<u8>,
}

/// A child that mounts an NTFS drive
struct NtfsMount {
    mount: DriveMount,
    /// What it says of how it went
    answer: PipeReader,
}

/// A VolAction::Mount's.
#[derive(Clone)]
struct DriveMount {
    dev: Vec<u8>,
    fs: FsType,
    id: String,
    mount_point: String,
    options: String,
}

pub(super) struct Volumes {
    pub list: RefCell<VolumeManager>,
    /// Lives as long as the session: its staging point goes with it.
    pub mounter: Rc<dyn Mounter>,
    /// Of volumes.json; None before the first one is written
    serial: Cell<Option<u64>>,
    /// By job
    checks: RefCell<BTreeMap<u32, Check>>,
    /// By device: a check that did not end when it was stopped
    stuck_checks: RefCell<BTreeMap<Vec<u8>, i32>>,
    /// By job
    ntfs_mounts: RefCell<BTreeMap<u32, NtfsMount>>,
    /// Mounts that wait for a late one at the same place to end
    ntfs_waiting: RefCell<Vec<VolAction>>,
}

impl Volumes {
    pub fn new(options: &Options, sysfs: &Sysfs) -> Self {
        let mounter: Rc<dyn Mounter> = if options.fake_hw {
            Rc::new(CommandMounter {
                mount: options.tool(b"mount"),
                umount: options.tool(b"umount"),
                log_file: sysfs.path(format!("{LOG_DIR}/mount.log")),
                env: options.child_env(),
            })
        } else {
            let stage = sysfs.path(PRIVATE_STAGE_DIR);
            Rc::new(SyscallMounter::new(stage, Rc::new(RealMountSys::default())))
        };
        Self {
            list: RefCell::default(),
            mounter,
            serial: Cell::new(None),
            checks: RefCell::default(),
            stuck_checks: RefCell::default(),
            ntfs_mounts: RefCell::default(),
            ntfs_waiting: RefCell::default(),
        }
    }

    /// Whether the boot card's drive is listed.
    pub fn has_games_drive(&self) -> bool {
        self.list.borrow().volumes().values().any(|v| v.boot_disk)
    }

    /// Whether a child still mounts at this place: the drive was pulled and is back, or a clone of it is in.
    fn ntfs_mounts_at(&self, mount_point: &str) -> bool {
        let mounts = self.ntfs_mounts.borrow();
        mounts.values().any(|m| m.mount.mount_point == mount_point)
    }
}

/// Ends a drive's check (its process group) and sees it gone, 2 s at most: the next step may check or mount the same
/// device again, never under a check that still writes to it. False when it has not ended (it waits for a card that
/// does not answer).
fn stop_check(pid: i32) -> bool {
    [SIGTERM, SIGKILL].into_iter().any(|signal| {
        let _ = send_signal(-pid, signal);
        (0..100).any(|_| {
            let ended = sys::no_longer_runs(pid);
            if !ended {
                std::thread::sleep(Duration::from_millis(10));
            }
            ended
        })
    })
}

/// Why an NTFS volume mounted there takes no writes. The driver says it in the kernel's log only.
fn why_read_only(mount_point: &[u8]) -> ReadOnlyWhy {
    if windows_hibernated(mount_point) {
        ReadOnlyWhy::Hibernated
    } else {
        ReadOnlyWhy::Unclean
    }
}

fn dev_node(dev: &[u8]) -> Vec<u8> {
    text([b"/dev/", dev])
}

/// What the child that mounts an NTFS drive works with. The driver reads and fills the volume's whole journal (64 MB,
/// more on some) before mount(2) returns, whenever Windows had the drive last, and nobody can stop it meanwhile: in the
/// session itself a slow or damaged drive would hold up the Power key and every hotkey for as long.
struct NtfsWork {
    mounter: Rc<dyn Mounter>,
    sysfs: Sysfs,
    modprobe: SpawnSpec,
    mount: DriveMount,
}

impl NtfsWork {
    /// The kernel's NTFS driver is a module and is loaded for the first such drive: the kernel cannot load one itself
    /// here (STATIC_USERMODEHELPER). Only this one name, whatever a drive holds.
    fn load_driver(&self) -> Result<(), String> {
        let known = self.sysfs.read_all("/proc/filesystems").unwrap_or_default();
        if contains(&known, b"\tntfs\n") {
            return Ok(());
        }
        match run_wait(&self.modprobe, 10_000) {
            (0, _) => Ok(()),
            (code, why) => {
                let why = why.unwrap_or_else(|| format!("modprobe {code}"));
                Err(format!("the NTFS driver did not load ({why})"))
            }
        }
    }

    /// Mounts the drive. What it says is why the drive is read-only (empty: it is not), or why it is not mounted.
    fn run(&self) -> Result<&'static str, String> {
        let mount = &self.mount;
        let dir = self.sysfs.path(&mount.mount_point);
        self.load_driver()?;
        let dev = self.sysfs.path(dev_node(&mount.dev));
        self.mounter.mount(&dev, &dir, mount.fs, &mount.options)?;
        let info = self.sysfs.read_all(MOUNT_INFO).unwrap_or_default();
        let read_only =
            superblock_read_only_at(&parse_mount_info(&info), mount.mount_point.as_bytes());
        let why = if read_only {
            why_read_only(&dir).name()
        } else {
            ""
        };
        // The driver counts the free space after the mount, and whoever asks for it waits until it has: not Nano's
        // menu.
        let _ = sys::space(&dir);
        Ok(why)
    }

    /// The child's whole work: 0 when the drive is mounted.
    fn say(&self) -> i32 {
        let done = self.run();
        let said = match &done {
            Ok(why) => why,
            Err(why) => &why[..],
        };
        let said = &said.as_bytes()[..said.len().min(1000)];
        let mut out = std::io::stdout();
        let _ = out.write_all(said).and_then(|()| out.flush());
        i32::from(done.is_err())
    }
}

impl Session {
    // ---- What is there ----

    pub(super) fn on_block_uevent(&self, event: &Uevent) {
        let name = match event.get("DEVNAME") {
            b"" => last_name(&event.devpath),
            devname => last_name(devname),
        };
        match &event.action[..] {
            b"remove" => {
                self.log(format!("removed {}", show(name)));
                self.manage(|v| v.on_removed(name));
            }
            action @ (b"add" | b"change") => {
                self.check_nano_jail();
                self.look_at_block(name, Some(event));
                if action == b"change" && event.get("DEVTYPE") == b"disk" {
                    // The partition table may have changed: look at the disk's partitions again.
                    for other in self.sysfs.block_names() {
                        if other != name && self.sysfs.disk_of(&other) == name {
                            self.look_at_block(&other, None);
                        }
                    }
                }
            }
            _ => {}
        }
    }

    pub(super) fn coldplug(&self) {
        let names = self.sysfs.block_names();
        let names = self.volumes.list.borrow().coldplug_order(names);
        for name in names {
            self.look_at_block(&name, None);
        }
    }

    fn look_at_block(&self, name: &[u8], event: Option<&Uevent>) {
        let shown = show(name);
        let Some(mut dev) = self.sysfs.block_dev(name) else {
            self.log(format!("block device {shown} has no sysfs entry"));
            return;
        };
        if let Some(event) = event {
            if dev.partn == 0 {
                dev.partn = parse_int(event.get("PARTN")).map_or(0, |n| n as i32);
            }
            for (known, said) in [
                (&mut dev.part_name, "PARTNAME"),
                (&mut dev.part_uuid, "PARTUUID"),
            ] {
                if known.is_empty() {
                    *known = event.get(said).to_vec();
                }
            }
        }
        if dev.partition {
            let sector = self.sysfs.logical_block_size(&dev.disk);
            match read_part_table_file(&self.path(dev_node(&dev.disk)), sector) {
                Ok(table) => {
                    let (start, sectors) = (dev.start_sector, dev.size_bytes / 512);
                    dev.table = table.table;
                    dev.where_listed =
                        table.lists(dev.partn, start, sectors, sector, &dev.part_uuid);
                    if let Some(entry) = table.entry(dev.partn) {
                        dev.part_type.clone_from(&entry.part_type);
                        if dev.part_name.is_empty() {
                            dev.part_name.clone_from(&entry.name);
                        }
                    }
                }
                Err(no) => {
                    if no.unread {
                        dev.table = Table::Unread;
                    }
                    let disk = show(&dev.disk);
                    let why = no.why;
                    self.log(format!(
                        "the partition table of {disk} can't be read: {why}"
                    ));
                }
            }
        }
        match classify(&dev, &self.facts.boot) {
            Ok(()) => {
                dev.fs = probe_fs_file(&self.path(dev_node(name))).unwrap_or_default();
                let what = match dev.fs.fs {
                    Some(fs) => format!("{} {}", fs.name(), dev.fs.serial),
                    None => "no known filesystem".into(),
                };
                let label = match &dev.fs.label[..] {
                    b"" => String::new(),
                    label => format!(" \"{}\"", show(label)),
                };
                self.log(format!("drive {shown}: {what}{label}"));
            }
            Err(ignored) => {
                if dev.partition || !dev.disk_has_partitions {
                    self.log(format!("not a drive: {shown}, {}", ignored.why));
                }
            }
        }
        self.manage(|v| v.on_device(&dev, &self.facts.boot));
    }

    /// The mounts that an earlier session left. mountinfo, not /proc/mounts: its superblock options tell a drive whose
    /// filesystem went read-only by itself from one the session mounted read-only (W8-IDMAP-16).
    pub(super) fn adopt_mounts(&self) {
        let Some(info) = self.sysfs.read_all(MOUNT_INFO) else {
            return;
        };
        let mounts = parse_mount_info(&info);
        for (i, m) in mounts.iter().enumerate() {
            let Some(id) = m.mount_point.strip_prefix(b"/storage/") else {
                continue;
            };
            let of_drive = m.source.starts_with(b"/dev/") && !id.is_empty() && !id.contains(&b'/');
            // The ports' image is the PortsImage module's.
            if !of_drive || m.mount_point == PORTS_DIR.as_bytes() {
                continue;
            }
            let (source, at) = (show(m.source), show(m.mount_point));
            // A mount its device knows nothing of is of a card pulled while no session ran: the card, put in again, is
            // another device. Taken for that card's, it would take saves and lose them.
            if !self.options.fake_hw && device_hold(&self.path(m.source)) == DeviceHold::Free {
                let top = mounts[i + 1..]
                    .iter()
                    .all(|o| o.mount_point != m.mount_point);
                let mut failed = String::new();
                if top {
                    match self
                        .volumes
                        .mounter
                        .unmount(&self.path(m.mount_point), true)
                    {
                        Ok(()) => self.unlink_media(id),
                        Err(why) => failed = format!("; detaching it failed: {why}"),
                    }
                }
                self.log(format!(
                    "{source} at {at} is of a card that was pulled{failed}"
                ));
                continue;
            }
            let read_only = m.fs_type == b"ntfs" && superblock_takes_no_writes(m.super_options);
            let how = Mounted {
                ownership: m.ownership(),
                read_only_why: read_only.then(|| why_read_only(&self.path(m.mount_point))),
            };
            let mut list = self.volumes.list.borrow_mut();
            list.adopt_mounted(last_name(m.source), id, how);
            drop(list);
            self.log(format!("found {source} mounted at {at}"));
        }
    }

    // ---- What Nano reads ----

    /// The name that Android's /mnt/media_rw has for the drive
    fn media_link(&self, id: &[u8]) -> Vec<u8> {
        self.path(text([MEDIA_RW_DIR.as_bytes(), b"/", id]))
    }

    fn unlink_media(&self, id: &[u8]) {
        remove_file(&self.media_link(id));
    }

    pub(super) fn publish_volumes(&self) {
        let list = self.volumes.list.borrow().to_text();
        if let Err(why) = self.write_run_file(VOLUMES_JSON, list) {
            self.log(format!("cannot write volumes.json: {why}"));
            return;
        }
        // It goes on from an earlier session's.
        let serial = self.volumes.serial.get().unwrap_or_else(|| {
            let kept = parse_int(&self.get(KEY_VOLUMES_SERIAL));
            kept.and_then(|n| u64::try_from(n).ok()).unwrap_or(0)
        });
        self.volumes.serial.set(Some(serial + 1));
        self.set(KEY_VOLUMES_SERIAL, (serial + 1).to_string());
    }

    /// Whenever the set changes: a drive declined, or taken after a decline. False when it could not be saved.
    fn save_kept_read_only(&self) -> bool {
        let name = format!("{KEEP_READ_ONLY_DIR}/{KEEP_READ_ONLY_NAME}");
        let text = kept_read_only_text(self.volumes.list.borrow().kept_read_only());
        let saved =
            atomic_file::write(&self.path(&name), text.as_bytes(), &WriteOptions::default());
        saved
            .inspect_err(|why| self.log(format!("cannot save {name}: {why}")))
            .is_ok()
    }

    // ---- The manager's actions ----

    /// Tells the volume manager something and does what it answers.
    fn manage<A: IntoIterator<Item = VolAction>>(
        &self,
        tell: impl FnOnce(&mut VolumeManager) -> A,
    ) {
        let actions = tell(&mut self.volumes.list.borrow_mut());
        for action in actions {
            self.do_volume_action(action);
        }
        let changed = self.volumes.list.borrow_mut().take_changed();
        if changed {
            self.publish_volumes();
        }
    }

    fn do_volume_action(&self, action: VolAction) {
        match action {
            VolAction::Fsck { dev, fs, id, job } => self.check_drive(&dev, fs, &id, job),
            VolAction::KillFsck { dev, job } => self.stop_checking(dev, job),
            VolAction::Mount {
                ref mount_point,
                fs: FsType::Ntfs,
                ..
            } if self.volumes.ntfs_mounts_at(mount_point) => {
                if let VolAction::Mount { dev, .. } = &action {
                    let dev = show(dev);
                    self.log(format!(
                        "mounting {dev} waits for an earlier mount at {mount_point}"
                    ));
                }
                self.volumes.ntfs_waiting.borrow_mut().push(action);
            }
            VolAction::Mount {
                dev,
                fs,
                id,
                mount_point,
                options,
                for_nano,
                job,
            } => {
                let mount = DriveMount {
                    dev,
                    fs,
                    id,
                    mount_point,
                    options,
                };
                self.mount_drive(mount, for_nano, job);
            }
            VolAction::Unmount {
                dev,
                id,
                mount_point,
                lazy,
            } => {
                // A cover on the drive keeps it in the programs' namespaces, whatever this unmount says.
                self.modules.cover_drive(mount_point.as_bytes(), false);
                let done = self.volumes.mounter.unmount(&self.path(&mount_point), lazy);
                if done.is_err() {
                    self.modules.cover_drive(mount_point.as_bytes(), true);
                }
                if done.is_ok() || lazy {
                    self.unlink_media(id.as_bytes());
                }
                let detached = if lazy { " (detached)" } else { "" };
                self.log(match &done {
                    Ok(()) => format!("unmounted {mount_point}{detached}"),
                    Err(why) => format!("unmounting failed: {mount_point}{detached}: {why}"),
                });
                self.manage(|v| {
                    v.on_unmount_done(&dev, done.as_ref().copied().map_err(String::as_str));
                    None
                });
            }
            VolAction::TakeOwnership {
                dev,
                fs,
                id,
                mount_point,
                options,
            } => {
                let node = self.path(dev_node(&dev));
                let mounter = &self.volumes.mounter;
                self.modules.cover_drive(mount_point.as_bytes(), false);
                let done = mounter.take_ownership(&node, &self.path(&mount_point), fs, &options);
                if done.as_ref().map_or_else(|not| not.still_mounted, |_| true) {
                    self.modules.cover_drive(mount_point.as_bytes(), true);
                }
                let done = done.map_err(|not| self.not_taken(not, &id, &mount_point));
                if done.is_ok() {
                    self.log(format!(
                        "took {mount_point}'s top folder for nano; mounted writable ({options})"
                    ));
                }
                self.manage(|v| v.on_take_ownership_done(&dev, done));
            }
        }
    }

    fn not_taken(&self, mut not: NotTaken, id: &str, mount_point: &str) -> NotTaken {
        if !not.still_mounted {
            self.unlink_media(id.as_bytes());
        }
        // A superblock gone read-only (ext4 errors) refuses the writable mount: an error to report, not a decision to
        // ask for again.
        let info = self.sysfs.read_all(MOUNT_INFO).unwrap_or_default();
        not.fs_error = not.still_mounted
            && superblock_read_only_at(&parse_mount_info(&info), mount_point.as_bytes());
        let mounted = if not.still_mounted {
            ""
        } else {
            "; the drive is no longer mounted"
        };
        let error = if not.fs_error {
            "; its filesystem is read-only after an error"
        } else {
            ""
        };
        self.log(format!(
            "taking {mount_point}'s top folder failed: {}{mounted}{error}",
            not.why
        ));
        not
    }

    /// Whether the device must be neither checked nor mounted now. A USB card reader stays the same device when its
    /// card is changed, so a mount of the card before, detached with a game's file still open, would be repaired under
    /// its feet, or be handed out again as the new card's. Asked again for half a second when it is held: a mount just
    /// detached takes a moment to end.
    fn device_is_held(&self, dev: &[u8]) -> bool {
        {
            let mut stuck = self.volumes.stuck_checks.borrow_mut();
            if let Some(pid) = stuck.get(dev) {
                if !sys::no_longer_runs(*pid) {
                    return true;
                }
                stuck.remove(dev);
            }
        }
        let node = self.path(dev_node(dev));
        (0..25).all(|_| {
            let held = device_hold(&node) == DeviceHold::Held;
            if held {
                std::thread::sleep(Duration::from_millis(20));
            }
            held
        })
    }

    // ---- Checks ----

    fn check_drive(&self, dev: &[u8], fs: FsType, id: &str, job: u32) {
        let shown = show(dev);
        if self.device_is_held(dev) {
            self.log(format!("not checking {shown}: {STILL_HELD}"));
            self.manage(|v| v.on_fsck_done(job, CheckEnd::StillHeld));
            return;
        }
        let (tool, repair) = match fs {
            FsType::Exfat => ("fsck.exfat", "-p"),
            FsType::Vfat => ("fsck.fat", "-a"),
            FsType::Ext4 | FsType::Ntfs | FsType::Bitlocker => ("e2fsck", "-p"),
        };
        let tool = self.options.tool(tool.as_bytes());
        let spec = SpawnSpec {
            log_file: self.path(format!("{LOG_DIR}/fsck.log")),
            ..SpawnSpec::new([tool, repair.into(), self.path(dev_node(dev))])
        };
        let pid = self.spawn_child(spec, Child::Check(job));
        self.log(format!("checking {shown} ({}, {id})", fs.name()));
        let Some(pid) = pid else {
            self.manage(|v| v.on_fsck_done(job, CheckEnd::Killed));
            return;
        };
        let name = format!("{FSCK_DIR}/{shown}.pid");
        let _ = self.write_run_file(&name, format!("{pid}\n"));
        let pid_file = self.path(&name);
        let check = Check { pid, pid_file };
        self.volumes.checks.borrow_mut().insert(job, check);
    }

    fn stop_checking(&self, dev: Vec<u8>, job: u32) {
        let check = self.volumes.checks.borrow_mut().remove(&job);
        if let Some(check) = check {
            self.log(format!("stopping the check of {}", show(&dev)));
            if !stop_check(check.pid) {
                let mut stuck = self.volumes.stuck_checks.borrow_mut();
                stuck.insert(dev, check.pid);
            }
            remove_file(&check.pid_file);
        }
    }

    pub(super) fn check_has_ended(&self, pid: i32, job: u32, end: End) {
        {
            let mut checks = self.volumes.checks.borrow_mut();
            // One that was stopped is no longer in the list.
            if checks.get(&job).is_some_and(|check| check.pid == pid)
                && let Some(check) = checks.remove(&job)
            {
                remove_file(&check.pid_file);
            }
        }
        self.log(format!("check {job} finished ({end})"));
        let end = match end.status {
            Status::Exited(code) => CheckEnd::Exited(code),
            Status::Signaled(_) | Status::Stopped => CheckEnd::Killed,
        };
        self.manage(|v| v.on_fsck_done(job, end));
    }

    // ---- Mounts ----

    fn mount_drive(&self, mount: DriveMount, for_nano: bool, job: Option<u32>) {
        let dir = self.path(&mount.mount_point);
        if self.device_is_held(&mount.dev) {
            return self.mount_done(&mount, Err(STILL_HELD.into()));
        }
        if atomic_file::make_dirs(&dir, 0o755).is_err() {
            let why = format!("cannot make {}", mount.mount_point);
            return self.mount_done(&mount, Err(why));
        }
        if !self.options.fake_hw
            && let Err(why) = set_immutable(&dir)
        {
            self.log(format!("immutable flag on {}: {why}", mount.mount_point));
        }
        let node = self.path(dev_node(&mount.dev));
        let mounter = &self.volumes.mounter;
        let done = if for_nano {
            let done = mounter.mount_for_nano(&node, &dir, mount.fs, &mount.options);
            done.map(|how| {
                let why = match &how.access {
                    NanoAccess::ReadOnly(why) if !why.is_empty() => {
                        format!(" (no idmapped mount: {why})")
                    }
                    _ => String::new(),
                };
                self.log(format!(
                    "{}'s top folder is {}:{}, mounted for nano {}{why}",
                    show(&mount.dev),
                    how.owner_uid,
                    how.owner_gid,
                    how.access.name()
                ));
                let ownership = match how.access {
                    NanoAccess::Owned => Ownership::Nano,
                    NanoAccess::Idmapped => Ownership::Idmapped,
                    NanoAccess::ReadOnly(_) => Ownership::NeedsDecision,
                    NanoAccess::FsError => Ownership::FsError,
                };
                Mounted {
                    ownership: Some(ownership),
                    read_only_why: None,
                }
            })
        } else if let (FsType::Ntfs, Some(job)) = (mount.fs, job) {
            match self.start_ntfs_mount(&mount, job) {
                Ok(()) => return, // ntfs_mount_ended goes on with it
                Err(why) => Err(why),
            }
        } else {
            let done = mounter.mount(&node, &dir, mount.fs, &mount.options);
            done.map(|()| Mounted::default())
        };
        self.mount_done(&mount, done);
    }

    fn mount_done(&self, mount: &DriveMount, done: Result<Mounted, String>) {
        let dev = show(&mount.dev);
        match &done {
            Ok(_) => {
                let link = self.media_link(mount.id.as_bytes());
                remove_file(&link);
                if let Err(e) = symlink(&mount.mount_point, path(&link)) {
                    self.log(format!("link {}: {}", show(&link), strerror(code(&e))));
                }
                let (at, options) = (&mount.mount_point, &mount.options);
                self.log(format!("mounted {dev} at {at} ({options})"));
                // The programs that run have got the drive without covers.
                self.modules.cover_drive(mount.mount_point.as_bytes(), true);
            }
            Err(why) => self.log(format!("mounting {dev} failed: {why}")),
        }
        self.manage(|v| v.on_mount_done(&mount.dev, done.as_ref().copied().map_err(|e| &e[..])));
    }

    fn start_ntfs_mount(&self, mount: &DriveMount, job: u32) -> Result<(), String> {
        let (answer, say) = std::io::pipe().map_err(|e| format!("pipe: {}", strerror(code(&e))))?;
        let log = self.path(TOOLS_LOG);
        let work = NtfsWork {
            mounter: Rc::clone(&self.volumes.mounter),
            sysfs: self.sysfs.clone(),
            modprobe: SpawnSpec {
                env: self.options.child_env(),
                log_file: log.clone(),
                ..SpawnSpec::new([self.options.tool(b"modprobe"), b"ntfs".into()])
            },
            mount: mount.clone(),
        };
        // Never executed: the child does the work and ends.
        let mut spec = SpawnSpec {
            log_file: log,
            ..SpawnSpec::of_work(["thimsy-ntfs-mount"], move || work.say())
        };
        let whole_work = spec.pre_exec.take();
        spec.pre_exec = Some(Rc::new(move || {
            let _ = stdout_to(&say);
            whole_work.as_ref().map_or(Ok(()), |work| work())
        }));
        if self.spawn_child(spec, Child::NtfsMount(job)).is_none() {
            return Err("the mount could not be started".into());
        }
        let mount = mount.clone();
        let mut mounts = self.volumes.ntfs_mounts.borrow_mut();
        mounts.insert(job, NtfsMount { mount, answer });
        Ok(())
    }

    pub(super) fn ntfs_mount_ended(&self, job: u32, status: Status) {
        let ended = self.volumes.ntfs_mounts.borrow_mut().remove(&job);
        let Some(NtfsMount { mount, mut answer }) = ended else {
            return;
        };
        let mut buffer = [0; 1024];
        let n = answer.read(&mut buffer).unwrap_or(0);
        let said = show(&buffer[..n]).into_owned();
        drop(answer);
        let detach = || {
            let dir = self.path(&mount.mount_point);
            self.volumes.mounter.unmount(&dir, true)
        };
        let ok = status == Status::Exited(0);
        if !matches!(status, Status::Exited(_)) {
            let _ = detach(); // killed (no memory left): perhaps with the mount already made
        }
        let dev = show(&mount.dev);
        let awaited = self.volumes.list.borrow().mount_awaited(&mount.dev, job);
        if !awaited {
            // Pulled meanwhile, or changed for another card.
            let undone = match ok.then(detach) {
                None => "it failed anyway".into(),
                Some(Ok(())) => "undone".into(),
                Some(Err(why)) => format!("undoing it failed: {why}"),
            };
            self.log(format!(
                "the mount of {dev} at {} came too late: {undone}",
                mount.mount_point
            ));
            for next in self.volumes.ntfs_waiting.take() {
                self.mount_if_awaited(next);
            }
            return;
        }
        let done = if ok {
            let kinds = [ReadOnlyWhy::Unclean, ReadOnlyWhy::Hibernated];
            let read_only_why = kinds.into_iter().find(|why| why.name() == said);
            if read_only_why.is_some() {
                self.log(format!("{dev} is read-only: {said}"));
            }
            Ok(Mounted {
                ownership: None,
                read_only_why,
            })
        } else if said.is_empty() {
            Err("the mount ended without a word".into())
        } else {
            Err(said)
        };
        self.mount_done(&mount, done);
    }

    fn mount_if_awaited(&self, action: VolAction) {
        let awaited = match &action {
            VolAction::Mount {
                dev,
                job: Some(job),
                ..
            } => self.volumes.list.borrow().mount_awaited(dev, *job),
            _ => false,
        };
        if awaited {
            self.manage(|_| Some(action));
        }
    }

    // ---- Requests ----

    /// How the drive itself is now, not a clone of it.
    fn drive_error(
        &self,
        dev: &[u8],
        done: impl Fn(VolState, Option<Ownership>) -> bool,
    ) -> Option<String> {
        let list = self.volumes.list.borrow();
        let volume = list.volumes().get(dev)?;
        (!done(volume.state, volume.ownership)).then(|| volume.error.clone())
    }

    pub(super) fn eject(&self, id: &[u8]) -> Result<(), String> {
        let state = self.volumes.list.borrow().by_id(id).map(|v| v.state);
        // A module holding a mount of the drive (the Usb module's MTP slot) lets go first.
        if state == Some(VolState::Mounted) {
            self.modules.release_drive(id)?;
        }
        let action = self.volumes.list.borrow().eject(id)?;
        let dev = dev_of(&action).to_vec();
        self.manage(|_| Some(action));
        match self.drive_error(&dev, |state, _| state == VolState::Ejected) {
            Some(why) => Err(why),
            None => Ok(()),
        }
    }

    pub(super) fn take_drive_ownership(&self, id: &[u8]) -> Result<(), String> {
        let was_kept = self.is_kept_read_only(id);
        let action = self.volumes.list.borrow().take_ownership(id)?;
        let dev = dev_of(&action).to_vec();
        self.manage(|_| Some(action));
        if !self.volumes.list.borrow().volumes().contains_key(&dev) {
            return Err("the drive went away".into());
        }
        if let Some(why) = self.drive_error(&dev, |_, owner| owner == Some(Ownership::Nano)) {
            return Err(why);
        }
        if was_kept {
            self.save_kept_read_only(); // the earlier "keep read-only" is over
        }
        Ok(())
    }

    fn is_kept_read_only(&self, id: &[u8]) -> bool {
        let list = self.volumes.list.borrow();
        list.kept_read_only().contains(&*show(id))
    }

    pub(super) fn keep_drive_read_only(&self, id: &[u8]) -> Result<(), String> {
        let was_kept = self.is_kept_read_only(id);
        let mut result = self.volumes.list.borrow_mut().keep_read_only(id);
        if result.is_ok() && !was_kept && !self.save_kept_read_only() {
            result = Err("the choice could not be saved".into()); // kept until the session restarts
        }
        self.manage(|_| None); // publishes the drive's new ownership
        result
    }
}

fn dev_of(action: &VolAction) -> &[u8] {
    match action {
        VolAction::Fsck { dev, .. }
        | VolAction::KillFsck { dev, .. }
        | VolAction::Mount { dev, .. }
        | VolAction::Unmount { dev, .. }
        | VolAction::TakeOwnership { dev, .. } => dev,
    }
}
