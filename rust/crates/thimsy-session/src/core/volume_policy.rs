// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Drives and volumes (IMPLEMENTATION F.1; plan 7.3; decisions I39, I40, I44). Pure: the loop describes each block
//! device (sysfs, its partition table entry and its filesystem, read by the io layer) and runs the actions this
//! returns.
//!
//! Which block devices are drives, per partition ([`classify`]):
//!   - never virtual devices (loop, ram, zram, dm, md, nbd, mtdblock, sr), an eMMC's hardware partitions (mmcblkNbootM,
//!     mmcblkNrpmb), or anything on an eMMC (device/type MMC);
//!   - never a whole disk that has partitions, nor anything under 1 MiB (extended-partition stubs);
//!   - on a GPT disk, only the types Android's vold mounts: Microsoft basic data and Linux filesystem data. So Linux
//!     reserved (the games entry D60firstboot is still making), Linux home (a "data" partition, on any card), root and
//!     the rest are never mounted;
//!   - on an MBR disk, not the types of a PC's own partitions: EFI system (a Ventoy or Rufus stick has one beside its
//!     real partition), Windows recovery, swap, and members of an LVM or RAID set, whose other disks a write here would
//!     leave behind;
//!   - on the boot disk (from /run/thimsy/bootdisk, as S00base resolved it), only the partition named "games" typed
//!     basic data; when its type can't be read, not even that;
//!   - a partition named "info" of at most 2 MiB is never a drive, whether or not the table was read: a never-booted
//!     Thimsy card's README stub (OA-33, W8-SMALL-10), basic data until its first boot retypes it. A larger partition
//!     that happens to be named info is not a stub;
//!   - when the disk's table can't be read, or has the partition somewhere else, with another length or not at all, no
//!     partition of it. The kernel is started with `gpt`: on a card that was a GPT card once and then got another
//!     system's MBR image, it finds the old GPT at the card's end and shows the old partitions, which lie across the
//!     new ones. Mounting or repairing one would destroy what is there now.
//!
//! A drive's id is its filesystem serial: FAT and exFAT "XXXX-XXXX" (upper case, as vold and blkid print it), ext4 its
//! UUID (lower case, dashed). An all-zero serial is no id (plan 7.3). Drives with the same id are clones of one card
//! and count as that card (OA-64 A54, replacing decision 17's refusal of both): one is used and the others are left
//! unused ("duplicate") until it goes. The one used is the one attached first: a mounted drive (a mount a respawned
//! session adopted included) keeps its place, then one being checked, else the earliest to arrive. At start the drives
//! arrive in slot order (D10cards and the session's coldplug walk /sys/class/block by name: mmcblk1, mmcblk2, then
//! sda...), so there the lower slot wins (decided by the coordinator, for owner audit). When the one used goes, or its
//! check or mount fails, the next is used in its place. An ejected one keeps its place until it is taken out.
//!
//! A drive that was not cleanly unmounted is checked first (OA-13; vfat: fsck.fat -a, exFAT: fsck.exfat -p, each when a
//! dirty flag is set; ext4: e2fsck -p, which looks itself), then mounted at /storage/<id>. Removing a mounted drive
//! detaches its mount; "eject" unmounts it fully.
//!
//! ext2/3/4 drives that are not read-only are mounted for Nano (OA-29, io/idmap.rs): as they are when their top folder
//! belongs to `nano` (1000), else through an idmapped mount that shows the owner as `nano`, else read-only with an
//! ownership decision pending; the "take-ownership" request then chowns the top folder and mounts the drive writable
//! ([`VolumeManager::take_ownership`]), and "keep-read-only" records that the user declined
//! ([`VolumeManager::keep_read_only`], which the session saves per drive id). A drive whose filesystem went read-only
//! by itself (ext4 errors) is a filesystem error, not a decision.
//!
//! NTFS drives (CU-DRIVERS-4) are treated as exFAT ones: the same owner, mount rules and place in the lists. There is
//! no repair program for NTFS here, so none is run. A volume Windows left unclean is mounted read-only, as is one the
//! driver itself mounts so (Windows is hibernated on it), and volumes.json says which it is ([`ReadOnlyWhy`]). Never by
//! force. The boot card's games drive is never NTFS: Thimsy makes it exFAT, and D60firstboot looks for no other of its
//! own. Its mount reads and writes far more than the others' (the driver loads, and a journal of 64 MB is emptied after
//! each use in Windows), so the session lets a child do it: the drive stays "checking" until the child says how it went
//! (the job of [`VolAction::Mount`]).

use std::collections::{BTreeMap, BTreeSet};

use thimsy_base::json::{self, Value};
use thimsy_base::{show, users};

use super::bytes::is_numbered;

/// GPT partition type GUIDs, upper case.
pub const TYPE_BASIC_DATA: &str = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7";
pub const TYPE_LINUX_DATA: &str = "0FC63DAF-8483-4772-8E79-3D69D8477DE4";
pub const TYPE_LINUX_RESERVED: &str = "8DA63339-0007-60C0-C436-083AC8230908";
pub const TYPE_LINUX_HOME: &str = "933AC7E1-2EB4-4F13-B844-0E14E2AEF915";

/// A drive's error when its check or its mount is not started because an earlier one still has the device.
pub const STILL_HELD: &str =
    "still in use by an earlier mount or check; take it out and put it in again";
/// A drive's error while its ownership is [`Ownership::FsError`].
const FS_ERROR: &str = "the filesystem went read-only after an error; check it on a computer";

/// A partition of this name on the boot disk is a drive.
const GAMES: &str = "games";
/// Mount points are in this folder, by id.
const STORAGE_DIR: &str = "/storage";
/// The advertised alias directory
const MEDIA_RW_DIR: &str = "/mnt/media_rw";
const MIN_SIZE_BYTES: u64 = 1 << 20;
/// A never-booted Thimsy card's info partition is 1 MiB (OA-33); anything up to 2 MiB named info is taken for that stub
/// (W8-SMALL-10).
const INFO_STUB_MAX_BYTES: u64 = 2 << 20;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum FsType {
    Vfat,
    Exfat,
    Ntfs,
    /// ext2, ext3 and ext4
    Ext4,
    /// A volume locked with BitLocker
    Bitlocker,
}

impl FsType {
    /// As mount(2) and volumes.json have it.
    pub fn name(self) -> &'static str {
        match self {
            Self::Vfat => "vfat",
            Self::Exfat => "exfat",
            Self::Ntfs => "ntfs",
            Self::Ext4 => "ext4",
            Self::Bitlocker => "bitlocker",
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct FsInfo {
    /// None when nothing known was found
    pub fs: Option<FsType>,
    /// vfat and exfat: "XXXX-XXXX"; ntfs: 16 hex digits, upper case; ext4: the UUID
    pub serial: String,
    pub label: Vec<u8>,
    /// A dirty flag is set (vfat, exfat); ntfs: not known to be left clean (io/blkid.rs)
    pub dirty: bool,
}

/// A disk's partition table, as it was read.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Table {
    /// What is on the disk is no table, or a broken one
    #[default]
    None,
    /// The disk could not be read, whatever is on it
    Unread,
    Gpt,
    Mbr,
}

#[derive(Clone, Debug)]
pub struct BlockDev {
    /// The kernel's name, such as "mmcblk1p5"
    pub name: Vec<u8>,
    /// The whole disk, such as "mmcblk1"; the name itself for a disk
    pub disk: Vec<u8>,
    pub partition: bool,
    /// The partition table entry, from 1 on; 0 when unknown
    pub partn: i32,
    /// The GPT's name for it (PARTNAME)
    pub part_name: Vec<u8>,
    /// PARTUUID, whose form says which table the kernel took; empty when unknown
    pub part_uuid: Vec<u8>,
    pub table: Table,
    /// GPT: the type GUID, upper case; MBR: two hex digits; empty when the table does not have the partition
    pub part_type: String,
    /// Where the kernel has the partition, in 512-byte sectors; 0 when unknown
    pub start_sector: u64,
    /// The table read has this partition, there and as long (io/blkid.rs)
    pub where_listed: bool,
    /// The disk's device/type is MMC
    pub emmc: bool,
    pub disk_has_partitions: bool,
    pub size_bytes: u64,
    pub read_only: bool,
    /// "sd", "usb", "virtio" or "other"
    pub kind: &'static str,
    pub fs: FsInfo,
}

impl Default for BlockDev {
    fn default() -> Self {
        Self {
            name: Vec::new(),
            disk: Vec::new(),
            partition: false,
            partn: 0,
            part_name: Vec::new(),
            part_uuid: Vec::new(),
            table: Table::None,
            part_type: String::new(),
            start_sector: 0,
            where_listed: true,
            emmc: false,
            disk_has_partitions: false,
            size_bytes: 0,
            read_only: false,
            kind: "",
            fs: FsInfo::default(),
        }
    }
}

#[derive(Clone, Debug, Default)]
pub struct BootDisk {
    /// Empty when unknown
    pub disk: Vec<u8>,
    pub emmc: bool,
}

/// Why a block device is no drive.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Ignored {
    pub why: String,
    /// The card's own table does not have it, or is none: what the kernel shows is left from an earlier use of the
    /// card. Never on the boot disk, nor while that is not known.
    pub wrong_table: bool,
}

/// mmcblkN followed by bootM or rpmb: an eMMC's hardware partitions.
fn is_emmc_hardware_part(name: &[u8]) -> bool {
    let Some(rest) = name.strip_prefix(b"mmcblk") else {
        return false;
    };
    let digits = rest.iter().take_while(|c| c.is_ascii_digit()).count();
    let rest = &rest[digits..];
    digits > 0 && (rest == b"rpmb" || is_numbered(rest, "boot"))
}

/// Whether the device is a drive; an error says why not.
pub fn classify(dev: &BlockDev, boot: &BootDisk) -> Result<(), Ignored> {
    let ignore = |why: String| {
        Err(Ignored {
            why,
            wrong_table: false,
        })
    };
    let no = |why: &str| ignore(why.to_owned());
    const VIRTUAL: [&[u8]; 9] = [
        b"loop",
        b"ram",
        b"zram",
        b"dm-",
        b"md",
        b"nbd",
        b"mtdblock",
        b"sr",
        b"fd",
    ];
    if VIRTUAL.iter().any(|v| dev.name.starts_with(v)) {
        return no("a virtual device");
    }
    if is_emmc_hardware_part(&dev.name) {
        return no("an eMMC hardware partition");
    }
    if dev.emmc {
        return no("on internal storage (eMMC)");
    }
    if !dev.partition && dev.disk_has_partitions {
        return no("a disk with partitions");
    }
    if dev.size_bytes < MIN_SIZE_BYTES {
        return no("under 1 MiB");
    }
    let on_boot_disk = !boot.disk.is_empty() && dev.disk == boot.disk;
    if dev.partition {
        if dev.part_name == b"info" && dev.size_bytes <= INFO_STUB_MAX_BYTES {
            return no("a Thimsy card's info stub (named info, 2 MiB or less)");
        }
        let unread = matches!(dev.table, Table::None | Table::Unread);
        if unread || !dev.where_listed {
            let why = if unread {
                "on a disk whose partition table can't be read"
            } else {
                "not where the card's partition table has it (left over from an older table)"
            };
            return Err(Ignored {
                why: why.to_owned(),
                wrong_table: dev.table != Table::Unread && !boot.disk.is_empty() && !on_boot_disk,
            });
        }
        if dev.table == Table::Gpt {
            match dev.part_type.as_str() {
                TYPE_BASIC_DATA | TYPE_LINUX_DATA => {}
                TYPE_LINUX_RESERVED => return no("typed Linux reserved"),
                "" => return no("type unknown is not a data type"),
                other => return ignore(format!("type {other} is not a data type")),
            }
        } else if let Some(why) = match dev.part_type.as_str() {
            "05" | "0f" | "85" => Some("an extended partition"),
            "ee" => Some("a protective MBR entry"),
            "00" => Some("a partition with no type (an ISO image's)"),
            "ef" => Some("an EFI system partition"),
            "12" => Some("a PC maker's recovery partition"),
            "27" => Some("a Windows recovery partition"),
            "82" => Some("a swap partition"),
            "8e" => Some("part of an LVM set"),
            "fd" => Some("part of a RAID set"),
            _ => None,
        } {
            return no(why);
        }
    }
    let is_games = dev.partition
        && dev.part_name == GAMES.as_bytes()
        && dev.table == Table::Gpt
        && dev.part_type == TYPE_BASIC_DATA;
    if on_boot_disk && !is_games {
        return ignore(format!(
            "on the boot disk (only its basic-data '{GAMES}' partition is a drive)"
        ));
    }
    Ok(())
}

/// The volume id for a filesystem; None without a filesystem or a serial, or when the serial is all zero.
pub fn volume_id(fs: &FsInfo) -> Option<&str> {
    let serial = fs.serial.as_bytes();
    let hex = |s: &[u8]| s.iter().all(|c| matches!(c, b'0'..=b'9' | b'A'..=b'F'));
    let shaped = match fs.fs? {
        FsType::Vfat | FsType::Exfat => {
            serial.len() == 9 && serial[4] == b'-' && hex(&serial[..4]) && hex(&serial[5..])
        }
        FsType::Ntfs => serial.len() == 16 && hex(serial),
        FsType::Ext4 => serial.len() == 36,
        FsType::Bitlocker => false,
    };
    let zero = serial.iter().all(|c| matches!(c, b'0' | b'-'));
    (shaped && !zero).then_some(&fs.serial)
}

/// "uid=1000,gid=1003,fmask=0002,dmask=0002".
pub fn fat_owner_options() -> String {
    let (uid, gid) = (users::UID_NANO, users::GID_LIBRARY);
    format!("uid={uid},gid={gid},fmask=0002,dmask=0002")
}

/// mount(8)-style options per plan 7.3. FAT and exFAT keep no owners, so their files are made to look owned by Nano's
/// user (OA-27; nonroot_nano_plan.md 4.2) and open to group library, which games and apps are in too (ROOT-ORDERS-1):
/// uid 1000, gid 1003, files and folders 0775 ([`fat_owner_options`]). A launch normally gets its own view of the card
/// (core/launch_views.rs); the group is what it writes with on a card put in while it runs. Nothing on the card
/// changes, so Android sees the same card.
///
/// NTFS gets the same owner and modes. errors=remount-ro: the driver's default, continue, writes to a volume marked
/// dirty. windows_names and nocase: no name Windows cannot open, and no two that differ only in capitals, as on exFAT.
/// nosymfollow as on ext4, since NTFS can hold links.
pub fn mount_options(fs: FsType, read_only: bool) -> String {
    let owner = fat_owner_options();
    let ro = if read_only { "ro," } else { "" };
    match fs {
        FsType::Vfat => {
            format!("{ro}utf8,shortname=mixed,dirsync,noatime,nodev,nosuid,noexec,flush,{owner}")
        }
        FsType::Exfat => format!("{ro}dirsync,noatime,nodev,nosuid,noexec,{owner}"),
        FsType::Ntfs => format!(
            "{ro}errors=remount-ro,windows_names,nocase,iocharset=utf8,dirsync,noatime,nodev,nosuid,noexec,\
             nosymfollow,{owner}"
        ),
        // nosymfollow: a link a game or another computer left on the card leads none of Nano's or root's programs off
        // it. A launch's own view follows them again (io/launch_views.rs).
        FsType::Ext4 | FsType::Bitlocker => {
            format!("{ro}noatime,nodev,nosuid,noexec,nosymfollow")
        }
    }
}

/// Whether a check runs before the mount.
pub fn fsck_needed(fs: FsType, dirty: bool, read_only: bool) -> bool {
    !read_only
        && match fs {
            FsType::Vfat | FsType::Exfat => dirty,
            FsType::Ext4 => true, // e2fsck looks at the state itself, and returns at once on a clean one
            FsType::Ntfs | FsType::Bitlocker => false, // no tool for it
        }
}

/// Whether the drive is mounted through the owner check (OA-29): ext2/3/4 that is not read-only.
pub fn mounts_for_nano(fs: FsType, read_only: bool) -> bool {
    fs == FsType::Ext4 && !read_only
}

/// Why an NTFS drive that could be written is mounted read-only (volumes.json's "read_only_why").
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ReadOnlyWhy {
    /// Its last computer was not done with it: Windows must look at it first
    Unclean,
    /// Windows on it is hibernated (Fast Startup's "shut down" too)
    Hibernated,
}

impl ReadOnlyWhy {
    pub fn name(self) -> &'static str {
        match self {
            Self::Unclean => "unclean",
            Self::Hibernated => "hibernated",
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum VolState {
    Checking,
    Mounted,
    Ejected,
    CheckFailed,
    MountFailed,
    Unsupported,
    NoId,
    Duplicate,
}

impl VolState {
    pub fn name(self) -> &'static str {
        match self {
            Self::Checking => "checking",
            Self::Mounted => "mounted",
            Self::Ejected => "ejected",
            Self::CheckFailed => "check_failed",
            Self::MountFailed => "mount_failed",
            Self::Unsupported => "unsupported",
            Self::NoId => "no_id",
            Self::Duplicate => "duplicate",
        }
    }
}

/// How a check ended.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum CheckEnd {
    Exited(i32),
    /// Ended by a signal, or not started
    Killed,
    /// Not started: an earlier mount or check still has the device
    StillHeld,
}

/// How Nano may use a mounted ext2/3/4 drive (OA-29).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Ownership {
    /// Its top folder belongs to nano: as it was, or after take-ownership
    Nano,
    /// The owner shows as nano through an idmapped mount
    Idmapped,
    /// No idmapped mount: read-only for Nano until the user lets Thimsy take it
    NeedsDecision,
    /// As NeedsDecision, but the user said no: Nano does not ask again (take-ownership still works when the user asks
    /// for it)
    Declined,
    /// The superblock is read-only by itself (ext4 found errors): read-only for Nano
    FsError,
}

impl Ownership {
    pub fn name(self) -> &'static str {
        match self {
            Self::Nano => "nano",
            Self::Idmapped => "idmapped",
            Self::NeedsDecision => "needs_decision",
            Self::Declined => "declined",
            Self::FsError => "fs_error",
        }
    }

    /// Whether it waits for the user to say that Thimsy may take the drive's top folder.
    fn is_pending(self) -> bool {
        matches!(self, Self::NeedsDecision | Self::Declined)
    }
}

/// Whether a comma-separated option list ("rw,nosuid,idmapped") holds the option.
pub fn has_mount_option(options: &[u8], option: &str) -> bool {
    options
        .split(|c| *c == b',')
        .any(|o| o == option.as_bytes())
}

/// Whether these superblock options (mountinfo's last field) are of a filesystem that takes no writes: "ro", or
/// "emergency_ro", which is all that ext4 shows from Linux 6.15 on when it stops writing after an error
/// (errors=remount-ro): the superblock then still says "rw", in statvfs too.
pub fn superblock_takes_no_writes(super_options: &[u8]) -> bool {
    has_mount_option(super_options, "ro") || has_mount_option(super_options, "emergency_ro")
}

/// One line of /proc/self/mountinfo (paths keep the kernel's octal escapes).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct MountInfo<'a> {
    pub mount_point: &'a [u8],
    /// This mount's: "rw" or "ro", then nosuid, nodev, idmapped and so on
    pub mount_options: &'a [u8],
    pub fs_type: &'a [u8],
    pub source: &'a [u8],
    /// The superblock's: "rw" or "ro", then the filesystem's own
    pub super_options: &'a [u8],
}

impl MountInfo<'_> {
    /// The ownership of an ext4 mount that a respawned session finds: a read-only superblock is a filesystem error (a
    /// drive mounted for Nano never has one on purpose); "idmapped" speaks for itself; "ro" of that mount only leaves
    /// the decision to make; else the drive is nano's. None for another filesystem. A kept decline is applied later
    /// ([`VolumeManager`]).
    pub fn ownership(&self) -> Option<Ownership> {
        if self.fs_type != b"ext4" {
            return None;
        }
        Some(if superblock_takes_no_writes(self.super_options) {
            Ownership::FsError
        } else if has_mount_option(self.mount_options, "idmapped") {
            Ownership::Idmapped
        } else if has_mount_option(self.mount_options, "ro") {
            Ownership::NeedsDecision
        } else {
            Ownership::Nano
        })
    }
}

/// The lines of /proc/self/mountinfo, in order; a malformed line is skipped.
pub fn parse_mount_info(text: &[u8]) -> Vec<MountInfo<'_>> {
    text.split(|c| *c == b'\n')
        .filter_map(|line| {
            // id parent major:minor root mount-point options [optional fields] - type source super-options
            let mut fields = line.split(|c| *c == b' ').filter(|f| !f.is_empty());
            let mount_point = fields.nth(4)?;
            let mount_options = fields.next()?;
            fields.find(|f| *f == b"-")?;
            Some(MountInfo {
                mount_point,
                mount_options,
                fs_type: fields.next()?,
                source: fields.next()?,
                super_options: fields.next()?,
            })
        })
        .collect()
}

/// Whether the topmost mount at the mount point has a superblock that takes no writes; false if nothing is there.
pub fn superblock_read_only_at(mounts: &[MountInfo<'_>], mount_point: &[u8]) -> bool {
    mounts
        .iter()
        .rfind(|m| m.mount_point == mount_point)
        .is_some_and(|top| superblock_takes_no_writes(top.super_options))
}

/// The drives the user chose to keep read-only, as the session saves them (W8-IDMAP-15): one id per line. A line that
/// is not shaped like a volume id (letters, digits and '-') is skipped.
pub fn parse_kept_read_only(text: &[u8]) -> BTreeSet<String> {
    text.split(|c| *c == b'\n')
        .filter(|id| (1..=64).contains(&id.len()))
        .filter(|id| id.iter().all(|c| c.is_ascii_alphanumeric() || *c == b'-'))
        .map(|id| show(id).into_owned())
        .collect()
}

pub fn kept_read_only_text(ids: &BTreeSet<String>) -> String {
    ids.iter().map(|id| format!("{id}\n")).collect()
}

#[derive(Clone, Debug)]
pub struct Volume {
    pub dev: Vec<u8>,
    pub disk: Vec<u8>,
    pub partn: i32,
    /// Empty when it has none
    pub id: String,
    pub fs: Option<FsType>,
    pub label: Vec<u8>,
    pub kind: &'static str,
    pub size_bytes: u64,
    pub boot_disk: bool,
    pub read_only: bool,
    pub state: VolState,
    /// Empty when there is none
    pub error: String,
    /// While mounted
    pub ownership: Option<Ownership>,
    /// With `read_only`, when that is not the device's own doing
    pub read_only_why: Option<ReadOnlyWhy>,
    /// The running check, while checking
    fsck_job: Option<u32>,
    /// The mount under way, while checking (ntfs)
    mount_job: Option<u32>,
    /// Checked or mounted, or on the way (not waiting as a duplicate)
    started: bool,
    /// Mounted at its mount point
    mounted: bool,
    /// The filesystem's dirty flag when it arrived
    dirty: bool,
    /// The order of arrival, for the clone rule (OA-64 A54)
    seq: u64,
}

impl Volume {
    /// Its check or its mount failed: it stays listed with its reason and holds no place among its clones.
    fn has_failed(&self) -> bool {
        matches!(self.state, VolState::CheckFailed | VolState::MountFailed)
    }

    /// `/storage/<id>`
    fn mount_point(&self) -> String {
        format!("{STORAGE_DIR}/{}", self.id)
    }

    /// Stops its check or unmounts it.
    fn release(&mut self, lazy: bool) -> Vec<VolAction> {
        let mut out = Vec::new();
        if let Some(job) = self.fsck_job.take() {
            let dev = self.dev.clone();
            out.push(VolAction::KillFsck { dev, job });
        }
        self.mount_job = None;
        if self.mounted {
            out.push(self.unmount(lazy));
            self.mounted = !lazy;
        }
        self.started = false;
        out
    }

    fn unmount(&self, lazy: bool) -> VolAction {
        VolAction::Unmount {
            dev: self.dev.clone(),
            id: self.id.clone(),
            mount_point: self.mount_point(),
            lazy,
        }
    }
}

/// What the loop does. `dev` is a kernel name, `mount_point` `/storage/<id>`.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum VolAction {
    Fsck {
        dev: Vec<u8>,
        fs: FsType,
        id: String,
        job: u32,
    },
    KillFsck {
        dev: Vec<u8>,
        job: u32,
    },
    Mount {
        dev: Vec<u8>,
        fs: FsType,
        id: String,
        mount_point: String,
        options: String,
        /// Through the owner check ([`mounts_for_nano`])
        for_nano: bool,
        /// Of an ntfs mount, which a child does
        job: Option<u32>,
    },
    Unmount {
        dev: Vec<u8>,
        id: String,
        mount_point: String,
        /// The device is gone: detach
        lazy: bool,
    },
    TakeOwnership {
        dev: Vec<u8>,
        fs: FsType,
        id: String,
        mount_point: String,
        options: String,
    },
}

/// How a mount came out.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Mounted {
    /// Of a mount with `for_nano`
    pub ownership: Option<Ownership>,
    /// An NTFS mount came out read-only, and for what the session found on it
    pub read_only_why: Option<ReadOnlyWhy>,
}

/// Why a drive's top folder could not be taken.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct NotTaken {
    pub why: String,
    /// False when the drive lost its mount on the way
    pub still_mounted: bool,
    /// It failed because the drive's superblock is read-only (the session read that from mountinfo).
    pub fs_error: bool,
}

/// A mount found at start.
struct Adopted {
    id: Vec<u8>,
    how: Mounted,
}

pub struct VolumeManager {
    nano_runs_as_nano: bool,
    volumes: BTreeMap<Vec<u8>, Volume>,
    adopted: BTreeMap<Vec<u8>, Adopted>,
    /// Partitions ignored for the table: the device and its disk
    wrong_table: BTreeMap<Vec<u8>, Vec<u8>>,
    /// [`Self::wrong_table_disks`] at the last [`Self::take_changed`]
    shown_wrong_table: Vec<Vec<u8>>,
    kept_read_only: BTreeSet<String>,
    next_job: u32,
    next_seq: u64,
    changed: bool,
}

impl Default for VolumeManager {
    fn default() -> Self {
        Self::new(true)
    }
}

/// Takes the next number of a count.
fn take_next(count: &mut u32) -> u32 {
    let n = *count;
    *count += 1;
    n
}

fn why_or(why: &str, otherwise: &str) -> String {
    if why.is_empty() { otherwise } else { why }.to_owned()
}

impl VolumeManager {
    /// `nano_runs_as_nano`: Nano is `nano` (uid 1000, OA-27), so ext2/3/4 drives are mounted for it
    /// ([`mounts_for_nano`], OA-29). False while Nano runs as root: root needs no mapping, and could not create files
    /// through one (uid 0 is not mapped in it), so the drives are mounted as they are.
    pub fn new(nano_runs_as_nano: bool) -> Self {
        Self {
            nano_runs_as_nano,
            volumes: BTreeMap::new(),
            adopted: BTreeMap::new(),
            wrong_table: BTreeMap::new(),
            shown_wrong_table: Vec::new(),
            kept_read_only: BTreeSet::new(),
            next_job: 1,
            next_seq: 1,
            changed: true,
        }
    }

    /// By kernel name.
    pub fn volumes(&self) -> &BTreeMap<Vec<u8>, Volume> {
        &self.volumes
    }

    /// The drive with this id; of clones the one used, never one that waits or failed beside it.
    pub fn by_id(&self, id: &[u8]) -> Option<&Volume> {
        let rank = |v: &Volume| match v.state {
            VolState::Duplicate => 0,
            _ if v.has_failed() => 1,
            _ => 2,
        };
        // The first of the best: max_by_key would give the last.
        let same = self.volumes.values().filter(|v| v.id.as_bytes() == id);
        same.reduce(|best, v| if rank(v) > rank(best) { v } else { best })
    }

    /// The order a respawned session looks at the block devices in: those it found mounted ([`Self::adopt_mounted`])
    /// first, so that no clone of one is checked or mounted before it is known.
    pub fn coldplug_order(&self, mut names: Vec<Vec<u8>>) -> Vec<Vec<u8>> {
        names.sort_by_key(|name| !self.adopted.contains_key(name));
        names
    }

    /// The disks that show nothing because of their partition table: at least one partition is ignored for it
    /// ([`Ignored::wrong_table`]) and no partition is listed. One that is listed, in any state, has a reason of its own
    /// (a failed check, an unknown filesystem), which this would hide. By name.
    pub fn wrong_table_disks(&self) -> Vec<Vec<u8>> {
        let mut disks: BTreeSet<_> = self.wrong_table.values().collect();
        for v in self.volumes.values() {
            disks.remove(&v.disk);
        }
        disks.into_iter().cloned().collect()
    }

    /// True once since the last call if what [`Self::to_json`] returns has changed.
    pub fn take_changed(&mut self) -> bool {
        let wrong = self.wrong_table_disks();
        if wrong != self.shown_wrong_table {
            self.shown_wrong_table = wrong;
            self.changed = true;
        }
        std::mem::take(&mut self.changed)
    }

    fn mount_action(&self, v: &Volume, fs: FsType) -> VolAction {
        VolAction::Mount {
            dev: v.dev.clone(),
            fs,
            id: v.id.clone(),
            mount_point: v.mount_point(),
            options: mount_options(fs, v.read_only),
            for_nano: self.nano_runs_as_nano && mounts_for_nano(fs, v.read_only),
            job: v.mount_job,
        }
    }

    /// A decision that the user made before is not asked for again.
    fn decided(&self, id: &str, ownership: Option<Ownership>) -> Option<Ownership> {
        if ownership == Some(Ownership::NeedsDecision) && self.kept_read_only.contains(id) {
            Some(Ownership::Declined)
        } else {
            ownership
        }
    }

    /// Checks the drive, then mounts it.
    fn start(&mut self, dev: &[u8]) -> Option<VolAction> {
        let v = self.volumes.get_mut(dev)?;
        v.started = true;
        v.error.clear();
        self.changed = true;
        if v.mounted {
            v.state = VolState::Mounted;
            if v.ownership == Some(Ownership::FsError) {
                v.error = FS_ERROR.to_owned();
            }
            return None;
        }
        v.state = VolState::Checking;
        v.ownership = None;
        let fs = v.fs?;
        if fsck_needed(fs, v.dirty, v.read_only) {
            let job = take_next(&mut self.next_job);
            v.fsck_job = Some(job);
            return Some(VolAction::Fsck {
                dev: v.dev.clone(),
                fs,
                id: v.id.clone(),
                job,
            });
        }
        if fs == FsType::Ntfs {
            v.mount_job = Some(take_next(&mut self.next_job));
        }
        Some(self.mount_action(&self.volumes[dev], fs))
    }

    /// Clones (OA-64 A54): one card. The one used is the one attached first: a mounted drive (a mount a respawned
    /// session adopted included), then one being checked, then the earliest to arrive; the rest wait as duplicates
    /// until it goes. One that failed gives way to any other, and keeps its own state and reason.
    fn resolve_duplicates(&mut self) -> Vec<VolAction> {
        let mut groups: BTreeMap<&str, Vec<&Volume>> = BTreeMap::new();
        for v in self.volumes.values() {
            if !v.id.is_empty() && !matches!(v.state, VolState::Unsupported | VolState::NoId) {
                groups.entry(&v.id).or_default().push(v);
            }
        }
        let rank = |v: &Volume| match v {
            _ if v.has_failed() => 0,
            Volume { mounted: true, .. } => 3,
            Volume { started: true, .. } => 2,
            _ => 1,
        };
        // The one used of each group, and the devices of all of it.
        let groups: Vec<(Vec<u8>, Vec<Vec<u8>>)> = groups
            .into_values()
            .filter_map(|group| {
                let used = group
                    .iter()
                    .max_by_key(|v| (rank(v), std::cmp::Reverse(v.seq)))?;
                Some((
                    used.dev.clone(),
                    group.iter().map(|v| v.dev.clone()).collect(),
                ))
            })
            .collect();
        let mut out = Vec::new();
        for (used, group) in groups {
            for dev in group.iter().filter(|dev| **dev != used) {
                let Some(v) = self.volumes.get_mut(dev) else {
                    continue;
                };
                if v.state == VolState::Duplicate || v.has_failed() {
                    continue;
                }
                out.extend(v.release(false));
                v.state = VolState::Duplicate;
                v.error = format!("a clone of {} (the same id), which is used", show(&used));
                self.changed = true;
            }
            let v = &self.volumes[&used];
            if v.state == VolState::Duplicate || !v.started {
                out.extend(self.start(&used));
            }
        }
        out
    }

    /// Drops a drive from the list, its check stopped and its mount detached.
    fn drop_volume(&mut self, dev: &[u8]) -> Vec<VolAction> {
        let Some(mut v) = self.volumes.remove(dev) else {
            return Vec::new();
        };
        self.changed = true;
        v.release(true)
    }

    /// A device appeared or changed ("add", "change"), already probed.
    pub fn on_device(&mut self, dev: &BlockDev, boot: &BootDisk) -> Vec<VolAction> {
        let class = classify(dev, boot);
        if class.as_ref().is_err_and(|ignored| ignored.wrong_table) {
            self.wrong_table.insert(dev.name.clone(), dev.disk.clone());
        } else {
            self.wrong_table.remove(&dev.name);
        }
        if class.is_err() {
            if !self.volumes.contains_key(&dev.name) {
                return Vec::new();
            }
            let mut out = self.drop_volume(&dev.name);
            out.extend(self.resolve_duplicates());
            return out;
        }

        let id = volume_id(&dev.fs).unwrap_or_default();
        let boot_disk = !boot.disk.is_empty() && dev.disk == boot.disk;
        let unclean = dev.fs.fs == Some(FsType::Ntfs) && dev.fs.dirty && !dev.read_only;
        let (state, error) = match dev.fs.fs {
            None => (
                VolState::Unsupported,
                "no FAT, exFAT, NTFS or ext4 filesystem",
            ),
            Some(FsType::Bitlocker) => (
                VolState::Unsupported,
                "locked with BitLocker; turn BitLocker off for this drive on its Windows computer",
            ),
            Some(FsType::Ntfs) if boot_disk => (
                VolState::Unsupported,
                "the card's games drive must be exFAT, not NTFS",
            ),
            Some(_) if id.is_empty() => (VolState::NoId, "the filesystem has no usable serial"),
            Some(_) => (VolState::Checking, ""),
        };
        let mut new = Volume {
            dev: dev.name.clone(),
            disk: dev.disk.clone(),
            partn: dev.partn,
            id: id.to_owned(),
            fs: dev.fs.fs,
            label: dev.fs.label.clone(),
            kind: dev.kind,
            size_bytes: dev.size_bytes,
            boot_disk,
            read_only: dev.read_only || unclean,
            state,
            error: error.to_owned(),
            ownership: None,
            read_only_why: unclean.then_some(ReadOnlyWhy::Unclean),
            fsck_job: None,
            mount_job: None,
            started: false,
            mounted: false,
            dirty: dev.fs.dirty,
            seq: 0,
        };

        let mut out = Vec::new();
        if let Some(old) = self.volumes.get_mut(&dev.name) {
            if !new.id.is_empty() && old.id == new.id && old.fs == new.fs {
                // The same drive again (D10cards' coldplug, a change event). A USB stick can turn itself read-only
                // while it is in. One mounted read-only stays so. An NTFS volume that is mounted, or is being, looks
                // unclean while it is in use: its mount says how it was.
                let (read_only, why) = if old.mounted || old.mount_job.is_some() {
                    (dev.read_only || old.read_only, old.read_only_why)
                } else {
                    (new.read_only, new.read_only_why)
                };
                if (&old.label, old.size_bytes, old.read_only, old.read_only_why)
                    != (&new.label, new.size_bytes, read_only, why)
                {
                    old.label = new.label;
                    old.size_bytes = new.size_bytes;
                    old.read_only = read_only;
                    old.read_only_why = why;
                    self.changed = true;
                }
                return out;
            }
            out = self.drop_volume(&dev.name);
        }

        new.seq = self.next_seq;
        self.next_seq += 1;
        if let Some(found) = self.adopted.remove(&dev.name)
            && found.id == new.id.as_bytes()
        {
            new.mounted = true;
            if new.fs == Some(FsType::Ntfs) {
                new.read_only_why = found.how.read_only_why.filter(|_| !dev.read_only);
                new.read_only = dev.read_only || new.read_only_why.is_some();
            }
            // A read-only device's drive is never mounted for Nano, so its "ro" decides nothing.
            let for_nano = new.fs.is_some_and(|fs| mounts_for_nano(fs, new.read_only));
            if self.nano_runs_as_nano && for_nano {
                new.ownership = self.decided(&new.id, found.how.ownership);
            }
        }
        self.volumes.insert(dev.name.clone(), new);
        self.changed = true;
        out.extend(self.resolve_duplicates());
        out
    }

    pub fn on_removed(&mut self, dev: &[u8]) -> Vec<VolAction> {
        self.adopted.remove(dev);
        self.wrong_table.remove(dev);
        if !self.volumes.contains_key(dev) {
            return Vec::new();
        }
        let mut out = self.drop_volume(dev);
        out.extend(self.resolve_duplicates());
        out
    }

    pub fn on_fsck_done(&mut self, job: u32, end: CheckEnd) -> Vec<VolAction> {
        let checked = |v: &&mut Volume| v.fsck_job == Some(job);
        let Some(v) = self.volumes.values_mut().find(checked) else {
            return Vec::new(); // a check whose drive went away meanwhile
        };
        v.fsck_job = None;
        let Some(fs) = v.fs.filter(|_| v.state == VolState::Checking) else {
            return Vec::new();
        };
        // 1: errors corrected; e2fsck's 2: a reboot advised (only matters for root).
        let most = if fs == FsType::Ext4 { 3 } else { 1 };
        v.error = match end {
            CheckEnd::Exited(code) if (0..=most).contains(&code) => {
                let dev = v.dev.clone();
                return vec![self.mount_action(&self.volumes[&dev], fs)];
            }
            CheckEnd::Exited(code) => format!("the check failed (exit {code})"),
            CheckEnd::Killed => "the check was killed".to_owned(),
            CheckEnd::StillHeld => STILL_HELD.to_owned(),
        };
        v.state = VolState::CheckFailed;
        self.changed = true;
        self.resolve_duplicates() // a clone that waits is used instead
    }

    /// `how`: how the mount came out, or why there is none (empty when nobody said).
    pub fn on_mount_done(&mut self, dev: &[u8], how: Result<Mounted, &str>) -> Vec<VolAction> {
        let Some(v) = self.volumes.get(dev) else {
            return Vec::new();
        };
        if v.state != VolState::Checking {
            return Vec::new();
        }
        let ownership = how.ok().and_then(|m| self.decided(&v.id, m.ownership));
        let Some(v) = self.volumes.get_mut(dev) else {
            return Vec::new();
        };
        v.mount_job = None;
        v.ownership = ownership;
        self.changed = true;
        match how {
            Ok(mounted) => {
                v.mounted = true;
                v.state = VolState::Mounted;
                v.error = match mounted.ownership {
                    Some(Ownership::FsError) => FS_ERROR.to_owned(),
                    _ => String::new(),
                };
                // Not of a stick with its own write protection: that is what the player has to know about it.
                if mounted.read_only_why.is_some() && (!v.read_only || v.read_only_why.is_some()) {
                    v.read_only = true;
                    v.read_only_why = mounted.read_only_why;
                }
                Vec::new()
            }
            Err(why) => {
                v.state = VolState::MountFailed;
                v.error = why_or(why, "mount failed");
                self.resolve_duplicates() // a clone that waits is used instead
            }
        }
    }

    /// Whether the end of that mount job is still waited for: not when its drive went away or came anew.
    pub fn mount_awaited(&self, dev: &[u8], job: u32) -> bool {
        self.volumes
            .get(dev)
            .is_some_and(|v| v.state == VolState::Checking && v.mount_job == Some(job))
    }

    pub fn on_unmount_done(&mut self, dev: &[u8], done: Result<(), &str>) {
        let Some(v) = self.volumes.get_mut(dev) else {
            return;
        };
        match done {
            Ok(()) => {
                v.mounted = false;
                if v.state == VolState::Mounted {
                    v.state = VolState::Ejected;
                }
                v.ownership = None;
                v.error.clear();
            }
            Err(why) => v.error = format!("still mounted: {}", why_or(why, "busy")),
        }
        self.changed = true;
    }

    /// The mounted drive with this id.
    fn mounted(&self, id: &[u8]) -> Result<&Volume, String> {
        self.volumes
            .values()
            .find(|v| v.id.as_bytes() == id && v.state == VolState::Mounted)
            .ok_or_else(|| format!("no mounted drive {}", show(id)))
    }

    /// Unmounts a mounted drive by id. An error if there is no such mounted drive.
    pub fn eject(&self, id: &[u8]) -> Result<VolAction, String> {
        self.mounted(id).map(|v| v.unmount(false))
    }

    /// The user agreed that Thimsy takes the drive's top folder (OA-29). An error if there is no such mounted drive or
    /// it has no ownership decision pending.
    pub fn take_ownership(&self, id: &[u8]) -> Result<VolAction, String> {
        let v = self.mounted(id)?;
        if v.ownership == Some(Ownership::FsError) {
            return Err(format!(
                "drive {}'s filesystem went read-only after an error",
                v.id
            ));
        }
        match (v.fs, v.ownership) {
            (Some(fs), Some(ownership)) if ownership.is_pending() => Ok(VolAction::TakeOwnership {
                dev: v.dev.clone(),
                fs,
                id: v.id.clone(),
                mount_point: v.mount_point(),
                options: mount_options(fs, false),
            }),
            _ => Err(not_pending(&v.id)),
        }
    }

    pub fn on_take_ownership_done(
        &mut self,
        dev: &[u8],
        done: Result<(), NotTaken>,
    ) -> Vec<VolAction> {
        let Some(v) = self
            .volumes
            .get_mut(dev)
            .filter(|v| v.state == VolState::Mounted)
        else {
            return Vec::new();
        };
        self.changed = true;
        let Err(not) = done else {
            v.ownership = Some(Ownership::Nano);
            v.error.clear();
            self.kept_read_only.remove(&v.id);
            return Vec::new();
        };
        if not.still_mounted && not.fs_error {
            v.ownership = Some(Ownership::FsError);
            v.error = FS_ERROR.to_owned();
            return Vec::new();
        }
        v.error = format!(
            "taking ownership failed: {}",
            why_or(&not.why, "unknown error")
        );
        if not.still_mounted {
            return Vec::new();
        }
        v.mounted = false;
        v.state = VolState::MountFailed;
        v.ownership = None;
        self.resolve_duplicates() // a clone that waits is used instead
    }

    /// The user declined that Thimsy takes the drive's top folder: it stays read-only and shows as
    /// [`Ownership::Declined`], now and at every later mount of that id. An error if there is no such mounted drive or
    /// it has no decision pending. The caller saves [`Self::kept_read_only`].
    pub fn keep_read_only(&mut self, id: &[u8]) -> Result<(), String> {
        let v = self.mounted(id)?;
        if !v.ownership.is_some_and(Ownership::is_pending) {
            return Err(not_pending(&v.id));
        }
        let (dev, id) = (v.dev.clone(), v.id.clone());
        self.kept_read_only.insert(id);
        if let Some(v) = self.volumes.get_mut(&dev)
            && v.ownership != Some(Ownership::Declined)
        {
            v.ownership = Some(Ownership::Declined);
            self.changed = true;
        }
        Ok(())
    }

    /// The ids the user declined for.
    pub fn kept_read_only(&self) -> &BTreeSet<String> {
        &self.kept_read_only
    }

    /// Those of earlier sessions (the saved list, at start).
    pub fn set_kept_read_only(&mut self, ids: BTreeSet<String>) {
        self.kept_read_only = ids;
    }

    /// A mount found at start (a respawned session): `/storage/<id>` from the device is mounted, as `how` says (read
    /// from its mount options; the reason as for [`Self::on_mount_done`]). An NTFS volume in use looks unclean to a
    /// probe, so of one that is mounted only this counts.
    pub fn adopt_mounted(&mut self, dev: &[u8], id: &[u8], how: Mounted) {
        let id = id.to_vec();
        self.adopted.insert(dev.to_vec(), Adopted { id, how });
    }

    pub fn to_json(&self) -> Value {
        let mut root = Value::default();
        root.set("version", 1);
        let volume = |v: &Volume| {
            let below = |dir: &str| match v.id.as_str() {
                "" => String::new(),
                id => format!("{dir}/{id}"),
            };
            let mut o = Value::default();
            o.set("id", v.id.as_str());
            o.set("state", v.state.name());
            o.set("path", below(STORAGE_DIR));
            o.set("media_rw", below(MEDIA_RW_DIR));
            o.set("dev", [b"/dev/", &v.dev[..]].concat());
            o.set("disk", v.disk.as_slice());
            o.set("partition", v.partn);
            o.set("fs", v.fs.map_or("", FsType::name));
            o.set("label", v.label.as_slice());
            o.set("kind", v.kind);
            o.set("boot_disk", v.boot_disk);
            o.set("read_only", v.read_only);
            if let Some(why) = v.read_only_why {
                o.set("read_only_why", why.name());
            }
            o.set("size_bytes", v.size_bytes.cast_signed());
            if let Some(ownership) = v.ownership {
                o.set("ownership", ownership.name());
            }
            if !v.error.is_empty() {
                o.set("error", v.error.as_str());
            }
            o
        };
        let volumes: Vec<_> = self.volumes.values().map(volume).collect();
        root.set("volumes", volumes);
        let wrong = self.wrong_table_disks();
        if !wrong.is_empty() {
            let wrong: Vec<Value> = wrong.into_iter().map(Value::from).collect();
            root.set("wrong_table", wrong);
        }
        root
    }

    /// What volumes.json holds: [`Self::to_json`] as text any JSON reader takes, whatever bytes a label has (an ext4
    /// label is cut at 16 bytes, which can be the middle of a letter).
    pub fn to_text(&self) -> Vec<u8> {
        let options = json::WriteOptions {
            indent: 2,
            ascii_only: true, // bytes that are no UTF-8 become U+FFFD
        };
        let mut text = json::write(&self.to_json(), options);
        text.push(b'\n');
        text
    }
}

fn not_pending(id: &str) -> String {
    format!("drive {id} has no ownership decision pending")
}
