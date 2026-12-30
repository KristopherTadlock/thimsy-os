// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The volume policy: which partitions are drives, and the check-mount-remove life of a drive. The device names follow
//! the ARC-D: mmcblk0 the eMMC, mmcblk1 the boot card (slot 1), mmcblk2 a second card.

use std::collections::BTreeSet;

use thimsy_base::json::{self, Value};

use crate::core::volume_policy::*;
use crate::testing::text;

const GIB: u64 = 1 << 30;
const FAT_ID: &str = "1234-ABCD";
const EXFAT_ID: &str = "9602-C755";
const NTFS_ID: &str = "01D7A5B2C3E4F506"; // CU-DRIVERS-4
const EXT_ID: &str = "0b1c2d3e-0000-4000-8000-00000000abcd";

fn part(disk: &str, n: i32, name: &str, part_type: &str) -> BlockDev {
    BlockDev {
        disk: disk.into(),
        name: format!("{disk}p{n}").into(),
        partition: true,
        partn: n,
        part_name: name.into(),
        table: Table::Gpt,
        part_type: part_type.into(),
        size_bytes: 8 * GIB,
        kind: "sd",
        ..BlockDev::default()
    }
}

/// An exFAT drive here was not cleanly unmounted, so it is checked before its mount
/// (a_clean_exfat_drive_is_mounted_without_a_check has a clean one).
fn with_fs(mut dev: BlockDev, fs: FsType, serial: &str) -> BlockDev {
    dev.fs = FsInfo {
        fs: Some(fs),
        serial: serial.into(),
        label: b"THIMSY".into(),
        dirty: fs == FsType::Exfat,
    };
    dev
}

fn dirty(mut dev: BlockDev) -> BlockDev {
    dev.fs.dirty = true;
    dev
}

fn boot_card() -> BootDisk {
    BootDisk {
        disk: b"mmcblk1".into(),
        emmc: false,
    }
}

/// The boot card's games partition.
fn games(fs: FsType, serial: &str) -> BlockDev {
    with_fs(part("mmcblk1", 5, "games", TYPE_BASIC_DATA), fs, serial)
}

/// The first partition of the card in slot 2.
fn slot2(fs: FsType, serial: &str) -> BlockDev {
    with_fs(part("mmcblk2", 1, "", TYPE_BASIC_DATA), fs, serial)
}

/// A USB drive's partition: its name sorts after every card's.
fn usb_part(name: &str, fs: FsType, serial: &str) -> BlockDev {
    let mut dev = with_fs(part(&name[..3], 1, "", TYPE_BASIC_DATA), fs, serial);
    dev.name = name.into();
    dev.kind = "usb";
    dev
}

fn is_drive(dev: &BlockDev) -> bool {
    classify(dev, &boot_card()).is_ok()
}

fn why_not(dev: &BlockDev) -> String {
    classify(dev, &boot_card()).expect_err("no drive").why
}

/// The device of an action.
fn dev_of(action: &VolAction) -> String {
    let (VolAction::Fsck { dev, .. }
    | VolAction::KillFsck { dev, .. }
    | VolAction::Mount { dev, .. }
    | VolAction::Unmount { dev, .. }
    | VolAction::TakeOwnership { dev, .. }) = action;
    text(dev)
}

/// The job of the one check among the actions.
fn fsck_job(actions: &[VolAction]) -> u32 {
    let jobs: Vec<u32> = actions
        .iter()
        .filter_map(|a| match a {
            VolAction::Fsck { job, .. } => Some(*job),
            _ => None,
        })
        .collect();
    assert_eq!(jobs.len(), 1, "one check: {actions:?}");
    jobs[0]
}

fn is_mount(action: &VolAction) -> bool {
    matches!(action, VolAction::Mount { .. })
}

/// The one action, which mounts this device.
#[track_caller]
fn assert_mounts(actions: &[VolAction], dev: &str) {
    assert_eq!(actions.len(), 1, "{actions:?}");
    assert!(is_mount(&actions[0]), "{actions:?}");
    assert_eq!(dev_of(&actions[0]), dev);
}

/// A manager, asked in the tests' words.
#[derive(Default)]
struct Drives(VolumeManager);

impl std::ops::Deref for Drives {
    type Target = VolumeManager;
    fn deref(&self) -> &VolumeManager {
        &self.0
    }
}

impl std::ops::DerefMut for Drives {
    fn deref_mut(&mut self) -> &mut VolumeManager {
        &mut self.0
    }
}

impl Drives {
    fn device(&mut self, dev: &BlockDev) -> Vec<VolAction> {
        self.0.on_device(dev, &boot_card())
    }

    fn removed(&mut self, dev: &str) -> Vec<VolAction> {
        self.0.on_removed(dev.as_bytes())
    }

    fn mounted(&mut self, dev: &str) -> Vec<VolAction> {
        self.0.on_mount_done(dev.as_bytes(), Ok(Mounted::default()))
    }

    fn mounted_as(&mut self, dev: &str, ownership: Ownership) -> Vec<VolAction> {
        let how = Mounted {
            ownership: Some(ownership),
            ..Mounted::default()
        };
        self.0.on_mount_done(dev.as_bytes(), Ok(how))
    }

    fn mounted_read_only(&mut self, dev: &str, why: ReadOnlyWhy) {
        let how = Mounted {
            read_only_why: Some(why),
            ..Mounted::default()
        };
        self.0.on_mount_done(dev.as_bytes(), Ok(how));
    }

    fn not_mounted(&mut self, dev: &str, why: &str) -> Vec<VolAction> {
        self.0.on_mount_done(dev.as_bytes(), Err(why))
    }

    fn checked(&mut self, job: u32, code: i32) -> Vec<VolAction> {
        self.0.on_fsck_done(job, CheckEnd::Exited(code))
    }

    fn unmounted(&mut self, dev: &str) {
        self.0.on_unmount_done(dev.as_bytes(), Ok(()));
    }

    #[track_caller]
    fn volume(&self, dev: &str) -> &Volume {
        let v = self.0.volumes().get(dev.as_bytes());
        v.unwrap_or_else(|| panic!("{dev} is not listed"))
    }

    #[track_caller]
    fn state(&self, dev: &str) -> VolState {
        self.volume(dev).state
    }

    #[track_caller]
    fn id(&self, id: &str) -> &Volume {
        self.0.by_id(id.as_bytes()).expect("a drive of the id")
    }

    /// The n-th drive of volumes.json.
    fn json(&self, n: usize) -> Value {
        self.0.to_json()["volumes"].elements()[n].clone()
    }

    fn wrong_table(&self) -> Vec<String> {
        self.0.wrong_table_disks().iter().map(text).collect()
    }
}

/// A member's text; empty when it has none.
fn string(volume: &Value, key: &str) -> String {
    text(volume[key].as_bytes().unwrap_or_default())
}

// --- classify ------------------------------------------------------------------------------------

/// As the UEFI and Discoverable Partitions specifications have them, and D60firstboot, genimage.cfg and every PC write
/// them. The other tests use the names, so a slip in one would not show there.
#[test]
fn the_partition_types_are_the_ones_on_real_cards() {
    assert_eq!(TYPE_BASIC_DATA, "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7");
    assert_eq!(TYPE_LINUX_DATA, "0FC63DAF-8483-4772-8E79-3D69D8477DE4");
    assert_eq!(TYPE_LINUX_RESERVED, "8DA63339-0007-60C0-C436-083AC8230908");
    assert_eq!(TYPE_LINUX_HOME, "933AC7E1-2EB4-4F13-B844-0E14E2AEF915");
}

#[test]
fn the_boot_disks_games_partition_is_a_drive_once_it_is_basic_data() {
    assert!(is_drive(&part("mmcblk1", 5, "games", TYPE_BASIC_DATA)));
    // Still being made by D60firstboot: typed Linux reserved.
    assert!(!is_drive(&part("mmcblk1", 5, "games", TYPE_LINUX_RESERVED)));
}

#[test]
fn other_partitions_of_the_boot_disk_are_not_drives() {
    const ROOT: &str = "B921B045-1DF0-41C3-AF44-4C6F280D3FAE";
    assert!(!is_drive(&part("mmcblk1", 4, "data", TYPE_LINUX_HOME)));
    assert!(!is_drive(&part("mmcblk1", 3, "root", ROOT)));
    assert!(!is_drive(&part("mmcblk1", 1, "uboot", TYPE_LINUX_RESERVED)));
    // A basic-data partition on the root device without the games name: not a drive either.
    assert!(!is_drive(&part("mmcblk1", 6, "stuff", TYPE_BASIC_DATA)));
    // The games name with an unreadable table: the type can't be checked, so no.
    let mut unread = part("mmcblk1", 5, "games", "");
    unread.table = Table::None;
    assert!(!is_drive(&unread));
}

#[test]
fn a_second_card_with_a_data_partition() {
    // Another Thimsy card in slot 2: its data partition (Linux home) is never a drive...
    assert!(!is_drive(&part("mmcblk2", 4, "data", TYPE_LINUX_HOME)));
    // ...even when its table can't be read and only the name is known...
    let mut unread = part("mmcblk2", 4, "data", "");
    unread.table = Table::None;
    assert!(!is_drive(&unread));
    // ...but its games partition is, like any basic-data or Linux-data partition.
    assert!(is_drive(&part("mmcblk2", 5, "games", TYPE_BASIC_DATA)));
    assert!(is_drive(&part("mmcblk2", 1, "", TYPE_LINUX_DATA)));
    assert!(!is_drive(&part("mmcblk2", 5, "games", TYPE_LINUX_RESERVED)));
}

/// A second Thimsy card that never booted still has its 1 MiB info stub: FAT12, typed basic data until its first boot
/// retypes it (OA-33). Its type passes, but name and size mark it a stub.
#[test]
fn a_second_never_booted_cards_info_stub_is_not_a_drive_when_its_table_is_read() {
    let mut info = with_fs(
        part("mmcblk2", 5, "info", TYPE_BASIC_DATA),
        FsType::Vfat,
        FAT_ID,
    );
    info.size_bytes = 1024 * 1024;
    assert!(!is_drive(&info));
    assert!(why_not(&info).contains("info stub"));
    // Up to 2 MiB counts as the stub.
    info.size_bytes = 2 * 1024 * 1024;
    assert!(!is_drive(&info));
    // Just over 2 MiB is not a stub.
    info.size_bytes = 2 * 1024 * 1024 + 512;
    assert!(is_drive(&info));
}

/// With the table unread, only the name and size are known.
#[test]
fn a_second_never_booted_cards_info_stub_is_not_a_drive_when_its_table_is_unread() {
    let mut info = with_fs(part("mmcblk2", 5, "info", ""), FsType::Vfat, FAT_ID);
    info.table = Table::None;
    info.size_bytes = 1024 * 1024;
    assert!(!is_drive(&info));
    assert!(why_not(&info).contains("info stub"));
}

/// Someone's own 8 GiB partition that happens to be named info: not a Thimsy stub.
#[test]
fn a_large_user_partition_named_info_is_still_a_drive() {
    let info = part("mmcblk2", 1, "info", TYPE_BASIC_DATA);
    assert!(is_drive(&with_fs(info, FsType::Exfat, "5678-9ABC")));
}

#[test]
fn the_emmc_is_never_a_drive() {
    let mut dev = part("mmcblk0", 17, "userdata", TYPE_BASIC_DATA);
    dev.emmc = true; // device/type is MMC
    assert!(!is_drive(&dev));
    assert!(why_not(&dev).contains("eMMC"));
    for name in ["mmcblk0boot0", "mmcblk0rpmb"] {
        let hardware = BlockDev {
            name: name.into(),
            disk: name.into(),
            size_bytes: 4 * 1024 * 1024,
            ..BlockDev::default()
        };
        assert!(!is_drive(&hardware), "{name}");
    }
    // Booted from the eMMC itself: still nothing of it.
    let boot = BootDisk {
        disk: b"mmcblk0".into(),
        emmc: true,
    };
    assert!(classify(&dev, &boot).is_err());
}

#[test]
fn whole_disks_and_odd_devices() {
    let mut disk = BlockDev {
        name: b"sda".into(),
        disk: b"sda".into(),
        size_bytes: 16 * GIB,
        disk_has_partitions: true,
        ..BlockDev::default()
    };
    assert!(!is_drive(&disk));
    disk.disk_has_partitions = false; // a superfloppy USB stick
    assert!(is_drive(&disk));
    disk.name = b"loop0".into();
    disk.disk = b"loop0".into();
    assert!(!is_drive(&disk));
    let mut ext = BlockDev {
        name: b"sda2".into(),
        disk: b"sda".into(),
        partition: true,
        table: Table::Mbr,
        part_type: "05".into(),
        size_bytes: 1024,
        ..BlockDev::default()
    };
    assert!(!is_drive(&ext));
    ext.size_bytes = 8 * GIB;
    for part_type in ["05", "0f", "85", "ee"] {
        ext.part_type = part_type.into();
        assert!(!is_drive(&ext), "{part_type}");
    }
    ext.part_type = "0c".into();
    assert!(is_drive(&ext));
    ext.size_bytes = 1024 * 1024 - 512; // under 1 MiB, whatever its type
    assert!(!is_drive(&ext));
    ext.size_bytes = 1024 * 1024;
    assert!(is_drive(&ext));
}

#[test]
fn virtual_devices_and_partitions_of_an_unread_table_are_not_drives() {
    for name in [
        "loop0",
        "ram0",
        "zram0",
        "dm-0",
        "md0",
        "nbd0",
        "mtdblock0",
        "sr0",
        "fd0",
    ] {
        let dev = BlockDev {
            name: name.into(),
            disk: name.into(),
            size_bytes: GIB,
            ..BlockDev::default()
        };
        assert!(!is_drive(&dev), "{name}");
    }
    // A card or a PC's disk whose table can't be read: nothing tells its system partitions from the rest.
    for name in ["uboot", "data", "games", "EFI system partition", ""] {
        let mut unread = part("mmcblk2", 1, name, "");
        unread.table = Table::None;
        assert!(!is_drive(&unread), "{name}");
    }
}

/// A Thimsy card written over with another system's MBR image: the kernel still finds the old GPT at the card's end and
/// shows the old games partition, across the new system's storage.
#[test]
fn a_partition_left_from_an_older_table_is_not_a_drive() {
    let mut old = with_fs(
        part("mmcblk2", 6, "games", TYPE_BASIC_DATA),
        FsType::Exfat,
        EXFAT_ID,
    );
    old.table = Table::Mbr;
    old.part_type.clear();
    old.where_listed = false;
    assert!(!is_drive(&old));
    let mut m = Drives::default();
    assert!(m.device(&old).is_empty()); // neither checked nor mounted
    assert!(m.volumes().is_empty());
    // The old first partition can carry the new first one's type.
    old.partn = 1;
    old.part_type = "0c".into();
    assert!(!is_drive(&old));
    old.where_listed = true;
    assert!(is_drive(&old));
}

/// A Ventoy stick: its games on the first partition (07), its boot files on the second (ef, FAT).
#[test]
fn a_pcs_own_partitions_on_an_mbr_disk_are_not_drives() {
    let mut usb = usb_part("sda1", FsType::Exfat, "4E21-0000");
    usb.table = Table::Mbr;
    for part_type in ["00", "ef", "12", "27", "82", "8e", "fd"] {
        usb.part_type = part_type.into();
        assert!(!is_drive(&usb), "{part_type}");
    }
    // Empty: a logical partition, as the table read has the four primary ones only.
    for part_type in ["01", "04", "06", "07", "0b", "0c", "0e", "83", ""] {
        usb.part_type = part_type.into();
        assert!(is_drive(&usb), "{part_type}");
    }
}

#[test]
fn volume_ids() {
    let id = |fs: FsType, serial: &str| {
        let fs = FsInfo {
            fs: Some(fs),
            serial: serial.into(),
            ..FsInfo::default()
        };
        volume_id(&fs).map(str::to_owned)
    };
    assert_eq!(id(FsType::Exfat, EXFAT_ID).as_deref(), Some(EXFAT_ID));
    assert_eq!(id(FsType::Exfat, "0000-0000"), None);
    assert_eq!(id(FsType::Exfat, ""), None);
    assert_eq!(id(FsType::Ext4, EXT_ID).as_deref(), Some(EXT_ID));
    let zero = "00000000-0000-0000-0000-000000000000";
    assert_eq!(id(FsType::Ext4, zero), None);
    // As Android's vold names its folder.
    assert_eq!(id(FsType::Ntfs, NTFS_ID).as_deref(), Some(NTFS_ID));
    for bad in [
        "0000000000000000",
        "",
        "01D7A5B2",
        "01d7a5b2c3e4f506",
        "../../../../etc/x",
    ] {
        assert_eq!(id(FsType::Ntfs, bad), None, "{bad}");
    }
    assert_eq!(id(FsType::Bitlocker, NTFS_ID), None);
}

#[test]
fn mount_options_and_checks() {
    use FsType::*;
    // OA-27: FAT's files look owned by nano (uid 1000) and are group library's to write, for games and apps
    // (ROOT-ORDERS-1).
    let owner = "uid=1000,gid=1003,fmask=0002,dmask=0002";
    assert_eq!(fat_owner_options(), owner);
    let vfat = "utf8,shortname=mixed,dirsync,noatime,nodev,nosuid,noexec,flush";
    assert_eq!(mount_options(Vfat, false), format!("{vfat},{owner}"));
    let exfat = "dirsync,noatime,nodev,nosuid,noexec";
    assert_eq!(mount_options(Exfat, false), format!("{exfat},{owner}"));
    assert_eq!(mount_options(Exfat, true), format!("ro,{exfat},{owner}"));
    assert_eq!(
        mount_options(Ext4, false),
        "noatime,nodev,nosuid,noexec,nosymfollow"
    );
    // CU-DRIVERS-4: as exFAT's, never the driver's own errors=continue, and never a way round a dirty volume.
    let ntfs = "errors=remount-ro,windows_names,nocase,iocharset=utf8,dirsync,noatime,nodev,nosuid,noexec,nosymfollow";
    assert_eq!(mount_options(Ntfs, false), format!("{ntfs},{owner}"));
    assert_eq!(mount_options(Ntfs, true), format!("ro,{ntfs},{owner}"));
    let has = |fs, ro, option| has_mount_option(mount_options(fs, ro).as_bytes(), option);
    assert!(!has(Ntfs, false, "force"));
    // Every drive is nosuid and nodev (the syscall mounter adds both again, W8-IDMAP-13).
    for fs in [Vfat, Exfat, Ntfs, Ext4] {
        for ro in [false, true] {
            assert!(has(fs, ro, "nosuid"), "{fs:?}");
            assert!(has(fs, ro, "nodev"), "{fs:?}");
        }
    }
    let (dirty, clean) = (true, false);
    assert!(!fsck_needed(Vfat, clean, false));
    assert!(fsck_needed(Vfat, dirty, false));
    assert!(!fsck_needed(Vfat, dirty, true));
    assert!(fsck_needed(Exfat, dirty, false));
    assert!(!fsck_needed(Exfat, dirty, true));
    assert!(!fsck_needed(Exfat, clean, false)); // OA-13: a clean card mounts with no check
    assert!(fsck_needed(Ext4, clean, false)); // e2fsck looks at the state itself
    assert!(!fsck_needed(Ext4, clean, true));
    assert!(!fsck_needed(Ntfs, dirty, false)); // there is no program that checks it
}

// --- the manager ---------------------------------------------------------------------------------

/// What the exit status of a check means: 1 is "errors corrected" for all three programs; e2fsck adds 2, "and restart"
/// (which matters for a root filesystem only). Anything else is not mounted.
#[test]
fn a_mended_drive_is_mounted_and_a_damaged_one_is_not() {
    use FsType::*;
    for (fs, serial, code, mounts) in [
        (Vfat, FAT_ID, Some(0), true),
        (Vfat, FAT_ID, Some(1), true),
        (Vfat, FAT_ID, Some(2), false),
        (Exfat, FAT_ID, Some(0), true),
        (Exfat, FAT_ID, Some(1), true),
        (Exfat, FAT_ID, Some(2), false),
        (Exfat, FAT_ID, Some(4), false),
        (Ext4, EXT_ID, Some(0), true),
        (Ext4, EXT_ID, Some(1), true),
        (Ext4, EXT_ID, Some(2), true),
        (Ext4, EXT_ID, Some(3), true),
        (Ext4, EXT_ID, Some(4), false),
        (Ext4, EXT_ID, Some(8), false),
        (Ext4, EXT_ID, None, false),
    ] {
        let mut m = Drives::default();
        let job = fsck_job(&m.device(&dirty(slot2(fs, serial))));
        m.take_changed();
        let a = m.on_fsck_done(job, code.map_or(CheckEnd::Killed, CheckEnd::Exited));
        assert_eq!(
            a.iter().filter(|a| is_mount(a)).count(),
            usize::from(mounts),
            "{fs:?} exit {code:?}"
        );
        let want = if mounts {
            VolState::Checking
        } else {
            VolState::CheckFailed
        };
        assert_eq!(m.state("mmcblk2p1"), want, "{fs:?} exit {code:?}");
        assert_eq!(m.take_changed(), !mounts, "{fs:?} exit {code:?}"); // a failure is published
    }
}

#[test]
fn a_clean_exfat_drive_is_mounted_without_a_check() {
    let mut dev = slot2(FsType::Exfat, EXFAT_ID);
    dev.fs.dirty = false;
    let a = Drives::default().device(&dev);
    assert_mounts(&a, "mmcblk2p1");
    let VolAction::Mount { mount_point, .. } = &a[0] else {
        unreachable!()
    };
    assert_eq!(mount_point, "/storage/9602-C755");
}

#[test]
fn an_exfat_drive_is_checked_then_mounted() {
    let mut m = Drives::default();
    let a = m.device(&games(FsType::Exfat, EXFAT_ID));
    assert_eq!(a.len(), 1);
    let VolAction::Fsck { fs, job, .. } = a[0] else {
        panic!("{a:?}")
    };
    assert_eq!(fs, FsType::Exfat);
    assert_eq!(m.state("mmcblk1p5"), VolState::Checking);
    let a = m.checked(job, 1); // errors corrected
    assert_eq!(a.len(), 1);
    let VolAction::Mount {
        mount_point,
        options,
        ..
    } = &a[0]
    else {
        panic!("{a:?}")
    };
    assert_eq!(mount_point, "/storage/9602-C755");
    assert_eq!(
        options,
        "dirsync,noatime,nodev,nosuid,noexec,uid=1000,gid=1003,fmask=0002,dmask=0002"
    );
    assert!(m.mounted("mmcblk1p5").is_empty());
    assert_eq!(m.state("mmcblk1p5"), VolState::Mounted);

    assert!(m.take_changed());
    let j = m.to_json();
    assert_eq!(j["volumes"].elements().len(), 1);
    // All that linux/docs/session.md promises a reader.
    assert_eq!(j["version"].as_int(), Some(1));
    let v = m.json(0);
    for (key, want) in [
        ("id", "9602-C755"),
        ("state", "mounted"),
        ("path", "/storage/9602-C755"),
        ("media_rw", "/mnt/media_rw/9602-C755"),
        ("dev", "/dev/mmcblk1p5"),
        ("label", "THIMSY"),
        ("disk", "mmcblk1"),
        ("fs", "exfat"),
        ("kind", "sd"),
    ] {
        assert_eq!(string(&v, key), want, "{key}");
    }
    assert!(v["boot_disk"].as_bool(false));
    assert_eq!(v["partition"].as_int(), Some(5));
    assert!(!v["read_only"].as_bool(true));
    assert_eq!(v["size_bytes"].as_int(), Some(8 << 30));
}

/// Worn-out flash does that while it is in; the kernel says "change". Nano must not offer it for moving games onto.
#[test]
fn a_usb_stick_that_turns_itself_read_only_is_listed_so() {
    let mut m = Drives::default();
    let mut usb = usb_part("sda1", FsType::Vfat, FAT_ID);
    m.device(&usb);
    m.mounted("sda1");
    m.take_changed();
    usb.read_only = true;
    assert!(m.device(&usb).is_empty());
    assert!(m.take_changed());
    assert!(m.json(0)["read_only"].as_bool(false));
    // Said once; and a mount is not made writable by the device saying otherwise later.
    usb.read_only = false;
    assert!(m.device(&usb).is_empty());
    assert!(!m.take_changed());
    assert!(m.id(FAT_ID).read_only);
}

/// A card with no partition table in a USB reader: the reader's disk stays, "changed" to no size.
#[test]
fn a_card_pulled_from_its_reader_is_detached_and_its_clone_used() {
    let mut m = Drives::default();
    let mut reader = with_fs(BlockDev::default(), FsType::Vfat, FAT_ID);
    reader.name = b"sda".into();
    reader.disk = b"sda".into();
    reader.kind = "usb";
    reader.size_bytes = 8 * GIB;
    m.device(&reader);
    m.mounted("sda");
    assert!(m.device(&slot2(FsType::Vfat, FAT_ID)).is_empty());
    assert_eq!(m.state("mmcblk2p1"), VolState::Duplicate);
    reader.size_bytes = 0;
    reader.fs = FsInfo::default();
    let a = m.device(&reader);
    assert_eq!(a.len(), 2);
    // The unmount first: both use /storage/1234-ABCD.
    assert!(matches!(a[0], VolAction::Unmount { lazy: true, .. }));
    assert_eq!(dev_of(&a[0]), "sda");
    assert_mounts(&a[1..], "mmcblk2p1");
    assert!(!m.volumes().contains_key(b"sda".as_slice()));
}

#[test]
fn a_clean_fat_card_mounts_without_a_check_and_a_dirty_one_is_checked() {
    let card = slot2(FsType::Vfat, FAT_ID);
    assert_mounts(&Drives::default().device(&card), "mmcblk2p1");
    let a = Drives::default().device(&dirty(card));
    assert_eq!(a.len(), 1);
    fsck_job(&a);
}

#[test]
fn card_removed_mid_mount() {
    let mut m = Drives::default();
    let card = slot2(FsType::Exfat, "AAAA-0001");
    let job = fsck_job(&m.device(&card));
    let dev = b"mmcblk2p1".to_vec();
    assert_eq!(m.removed("mmcblk2p1"), [VolAction::KillFsck { dev, job }]);
    assert!(m.volumes().is_empty());
    // The killed check reports later: nothing is mounted.
    assert!(m.on_fsck_done(job, CheckEnd::Killed).is_empty());
    assert!(m.checked(job, 0).is_empty());
    // The same card back in: a new check, a new job.
    assert_ne!(fsck_job(&m.device(&card)), job);
    assert!(m.checked(job, 0).is_empty()); // the old job still means nothing
}

#[test]
fn card_removed_while_mounted_is_detached() {
    let mut m = Drives::default();
    m.device(&slot2(FsType::Vfat, FAT_ID));
    m.mounted("mmcblk2p1");
    let want = VolAction::Unmount {
        dev: b"mmcblk2p1".into(),
        id: FAT_ID.into(),
        mount_point: "/storage/1234-ABCD".into(),
        lazy: true,
    };
    assert_eq!(m.removed("mmcblk2p1"), [want]);
    assert!(m.volumes().is_empty());
}

/// Clones (OA-64 A54): drives with one id are one card. The one attached first is used; the others wait as duplicates
/// until it goes, then the next is used.
#[test]
fn of_two_clones_the_one_attached_first_is_used() {
    let mut m = Drives::default();
    let job = fsck_job(&m.device(&slot2(FsType::Exfat, EXFAT_ID)));
    // The first card's check goes on; the clone is neither checked nor mounted.
    let usb = usb_part("sda1", FsType::Exfat, EXFAT_ID);
    assert!(m.device(&usb).is_empty());
    assert_eq!(m.state("mmcblk2p1"), VolState::Checking);
    assert_eq!(m.state("sda1"), VolState::Duplicate);
    // Sorted by kernel name: mmcblk2p1, sda1.
    assert_eq!(string(&m.json(0), "state"), "checking");
    assert_eq!(string(&m.json(1), "state"), "duplicate");
    assert!(string(&m.json(1), "error").contains("mmcblk2p1"));
    assert_mounts(&m.checked(job, 0), "mmcblk2p1");
    m.mounted("mmcblk2p1");
    // The one used goes: the clone is used in its place.
    let a = m.removed("mmcblk2p1");
    fsck_job(&a);
    let check = a.iter().find(|a| matches!(a, VolAction::Fsck { .. }));
    assert_eq!(check.map(dev_of).as_deref(), Some("sda1"));
    assert_eq!(m.state("sda1"), VolState::Checking);
}

#[test]
fn a_clone_put_beside_a_mounted_card_is_ignored() {
    let mut m = Drives::default();
    m.device(&slot2(FsType::Vfat, FAT_ID));
    m.mounted("mmcblk2p1");
    // The card in use is not unmounted.
    assert!(m.device(&usb_part("sda1", FsType::Vfat, FAT_ID)).is_empty());
    assert_eq!(m.state("mmcblk2p1"), VolState::Mounted);
    assert_eq!(m.state("sda1"), VolState::Duplicate);
    assert_eq!(m.id(FAT_ID).dev, b"mmcblk2p1");
    // Removing the ignored clone changes nothing for the card in use.
    assert!(m.removed("sda1").is_empty());
    assert_eq!(m.state("mmcblk2p1"), VolState::Mounted);
}

/// D10cards sends the adds in /sys/class/block's name order: the boot card's games partition (slot 1), then the card in
/// slot 2, then a USB drive. A slot-2 clone of the boot card's games partition, and a USB clone of it, are ignored.
#[test]
fn at_start_the_lower_slot_is_used() {
    let id = "5E1F-0A11";
    let mut m = Drives::default();
    fsck_job(&m.device(&games(FsType::Exfat, id)));
    assert!(m.device(&slot2(FsType::Exfat, id)).is_empty());
    assert!(m.device(&usb_part("sda1", FsType::Exfat, id)).is_empty());
    assert_eq!(m.state("mmcblk1p5"), VolState::Checking);
    assert_eq!(m.state("mmcblk2p1"), VolState::Duplicate);
    assert_eq!(m.state("sda1"), VolState::Duplicate);
    // The slot-2 clone goes: the boot card is still the one used, the USB clone still ignored.
    assert!(m.removed("mmcblk2p1").is_empty());
    assert_eq!(m.state("sda1"), VolState::Duplicate);
}

/// A USB clone mounted first, then its twin in slot 2, whose name sorts before it. Eject asks about the drive by its
/// id: the one that is mounted is meant, not the one that waits.
#[test]
fn the_drive_of_an_id_is_the_clone_in_use() {
    let mut m = Drives::default();
    m.device(&usb_part("sda1", FsType::Vfat, FAT_ID));
    m.mounted("sda1");
    assert!(m.device(&slot2(FsType::Vfat, FAT_ID)).is_empty());
    assert_eq!(m.state("mmcblk2p1"), VolState::Duplicate);
    assert_eq!(m.id(FAT_ID).dev, b"sda1");
    let a = m.eject(FAT_ID.as_bytes()).expect("an unmount");
    assert_eq!(dev_of(&a), "sda1");
    // Ejected, it keeps its place: its twin does not come up under the id just let go.
    m.unmounted("sda1");
    assert_eq!(m.id(FAT_ID).state, VolState::Ejected);
    assert_eq!(m.state("mmcblk2p1"), VolState::Duplicate);
    // Taken out: now the twin is used.
    assert_mounts(&m.removed("sda1"), "mmcblk2p1");
}

/// The card in slot 2 is damaged; the copy of it in a USB reader is not.
#[test]
fn a_clone_is_used_when_the_first_ones_check_fails() {
    let mut m = Drives::default();
    let job = fsck_job(&m.device(&slot2(FsType::Exfat, EXFAT_ID)));
    let usb = usb_part("sda1", FsType::Exfat, EXFAT_ID);
    assert!(m.device(&usb).is_empty());
    let a = m.checked(job, 4);
    assert_eq!(a.len(), 1);
    assert_eq!(dev_of(&a[0]), "sda1");
    assert_mounts(&m.checked(fsck_job(&a), 0), "sda1");
    m.mounted("sda1");
    assert_eq!(m.id(EXFAT_ID).dev, b"sda1");
    // The damaged one still says what is wrong with it, and going away it changes nothing.
    assert_eq!(m.state("mmcblk2p1"), VolState::CheckFailed);
    assert!(m.volume("mmcblk2p1").error.contains("exit 4"));
    assert!(m.removed("mmcblk2p1").is_empty());
    assert_eq!(m.state("sda1"), VolState::Mounted);
}

#[test]
fn a_clone_is_used_when_the_first_one_cannot_be_mounted() {
    let card = slot2(FsType::Vfat, FAT_ID);
    let usb = usb_part("sda1", FsType::Vfat, FAT_ID);
    let mut m = Drives::default();
    m.device(&card);
    assert!(m.device(&usb).is_empty());
    assert_mounts(&m.not_mounted("mmcblk2p1", "Invalid argument"), "sda1");
    // Neither can be mounted: both say so, and neither is tried again and again.
    assert!(m.not_mounted("sda1", "Invalid argument").is_empty());
    assert_eq!(m.state("mmcblk2p1"), VolState::MountFailed);
    assert_eq!(m.state("sda1"), VolState::MountFailed);
    // A copy put in beside a card that failed earlier is used at once.
    let mut later = Drives::default();
    later.device(&card);
    later.not_mounted("mmcblk2p1", "Invalid argument");
    assert_mounts(&later.device(&usb), "sda1");
    assert_eq!(later.state("mmcblk2p1"), VolState::MountFailed);
}

#[test]
fn of_two_waiting_clones_the_earlier_one_is_next() {
    let mut m = Drives::default();
    m.device(&usb_part("sda1", FsType::Vfat, FAT_ID));
    m.mounted("sda1");
    m.device(&usb_part("sdb1", FsType::Vfat, FAT_ID));
    m.device(&slot2(FsType::Vfat, FAT_ID)); // sorts first
    let mounts: Vec<_> = m.removed("sda1").into_iter().filter(is_mount).collect();
    assert_mounts(&mounts, "sdb1");
    assert_eq!(m.state("mmcblk2p1"), VolState::Duplicate);
}

/// Two clean FAT clones, the USB one mounted. In name order the card in slot 2 would come first and, with no check to
/// wait for, be mounted over the USB drive at the same folder.
#[test]
fn a_respawned_session_looks_at_what_it_found_mounted_first() {
    let mut m = Drives::default();
    m.adopt_mounted(b"sda1", FAT_ID.as_bytes(), Mounted::default());
    let names = ["mmcblk1", "mmcblk2", "mmcblk2p1", "sda", "sda1"];
    let order = m.coldplug_order(names.map(Vec::from).into());
    let order: Vec<_> = order.iter().map(text).collect();
    assert_eq!(order, ["sda1", "mmcblk1", "mmcblk2", "mmcblk2p1", "sda"]);
    assert!(m.device(&usb_part("sda1", FsType::Vfat, FAT_ID)).is_empty());
    assert!(m.device(&slot2(FsType::Vfat, FAT_ID)).is_empty());
    assert_eq!(m.state("sda1"), VolState::Mounted);
    assert_eq!(m.state("mmcblk2p1"), VolState::Duplicate);
}

/// The USB clone was attached first and is mounted, but the kernel's "add" for the slot-2 clone comes before it. The
/// mount the session adopted wins: the other's check is stopped.
#[test]
fn a_respawned_session_keeps_the_clone_it_found_mounted() {
    let mut m = Drives::default();
    m.adopt_mounted(b"sda1", EXFAT_ID.as_bytes(), Mounted::default());
    let job = fsck_job(&m.device(&slot2(FsType::Exfat, EXFAT_ID)));
    let a = m.device(&usb_part("sda1", FsType::Exfat, EXFAT_ID));
    let dev = b"mmcblk2p1".to_vec();
    assert!(a.contains(&VolAction::KillFsck { dev, job }));
    assert!(!a.iter().any(is_mount));
    assert_eq!(m.state("sda1"), VolState::Mounted);
    assert_eq!(m.state("mmcblk2p1"), VolState::Duplicate);
    assert!(m.checked(job, 0).is_empty()); // the stopped check means nothing
}

#[test]
fn the_games_partition_appears_reserved_and_is_accepted_after_its_change() {
    let mut m = Drives::default();
    let mut dev = games(FsType::Exfat, "5E1F-0A11");
    dev.part_type = TYPE_LINUX_RESERVED.into();
    assert!(m.device(&dev).is_empty());
    assert!(m.volumes().is_empty());
    dev.part_type = TYPE_BASIC_DATA.into(); // D60firstboot retyped it and wrote "change"
    fsck_job(&m.device(&dev));
    // The same change again (or D10cards' coldplug) does nothing more.
    assert!(m.device(&dev).is_empty());
}

#[test]
fn emmc_partitions_never_show_up() {
    let mut m = Drives::default();
    let userdata = part("mmcblk0", 17, "userdata", TYPE_BASIC_DATA);
    let mut dev = with_fs(userdata, FsType::Ext4, EXT_ID);
    dev.emmc = true;
    assert!(m.device(&dev).is_empty());
    assert!(m.volumes().is_empty());
}

#[test]
fn eject_unmounts_fully() {
    let mut m = Drives::default();
    let card = slot2(FsType::Vfat, FAT_ID);
    m.device(&card);
    m.mounted("mmcblk2p1");
    assert!(!m.eject(b"FFFF-FFFF").expect_err("no such drive").is_empty());
    let a = m.eject(FAT_ID.as_bytes());
    assert!(matches!(a, Ok(VolAction::Unmount { lazy: false, .. })));
    // Busy first: still mounted, with the reason.
    m.on_unmount_done(b"mmcblk2p1", Err("Device or resource busy"));
    assert_eq!(m.state("mmcblk2p1"), VolState::Mounted);
    assert!(m.id(FAT_ID).error.contains("busy"));
    m.unmounted("mmcblk2p1");
    assert_eq!(m.state("mmcblk2p1"), VolState::Ejected);
    // An ejected drive stays ejected on a coldplug repeat; removing it drops it.
    assert!(m.device(&card).is_empty());
    assert!(m.removed("mmcblk2p1").is_empty());
}

#[test]
fn a_failed_check_is_shown_and_not_mounted() {
    let mut m = Drives::default();
    let card = slot2(FsType::Exfat, "AAAA-0001");
    let job = fsck_job(&m.device(&card));
    assert!(m.checked(job, 4).is_empty());
    assert_eq!(m.state("mmcblk2p1"), VolState::CheckFailed);
    assert_eq!(string(&m.json(0), "state"), "check_failed");
    // The same drive announced again is not checked again; taken out and put in, it is.
    assert!(m.device(&card).is_empty());
    m.removed("mmcblk2p1");
    fsck_job(&m.device(&card));
}

fn ntfs_stick() -> BlockDev {
    usb_part("sda1", FsType::Ntfs, NTFS_ID)
}

/// The options and the job of the one action, which is a mount.
#[track_caller]
fn the_mount(actions: &[VolAction]) -> (&str, Option<u32>, bool) {
    assert_eq!(actions.len(), 1, "{actions:?}");
    let VolAction::Mount {
        options,
        job,
        for_nano,
        ..
    } = &actions[0]
    else {
        panic!("{actions:?}")
    };
    (options, *job, *for_nano)
}

#[test]
fn a_clean_ntfs_drive_is_mounted_writable_as_an_exfat_one() {
    let mut m = Drives::default();
    let a = m.device(&ntfs_stick());
    let want = VolAction::Mount {
        dev: b"sda1".into(),
        fs: FsType::Ntfs,
        id: NTFS_ID.into(),
        mount_point: format!("/storage/{NTFS_ID}"),
        options: mount_options(FsType::Ntfs, false),
        for_nano: false,
        job: the_mount(&a).1,
    };
    assert_eq!(a, [want]);
    m.mounted("sda1");
    let v = m.json(0);
    assert_eq!(string(&v, "state"), "mounted");
    assert_eq!(string(&v, "fs"), "ntfs");
    assert!(!v["read_only"].as_bool(true));
    assert!(v.find(b"read_only_why").is_none());
}

#[test]
fn an_unclean_ntfs_drive_is_mounted_read_only_and_says_why() {
    let mut m = Drives::default();
    let a = m.device(&dirty(ntfs_stick())); // no check: nothing here can repair it
    assert_eq!(the_mount(&a).0, mount_options(FsType::Ntfs, true));
    m.mounted_read_only("sda1", ReadOnlyWhy::Unclean);
    let v = m.json(0);
    assert_eq!(string(&v, "state"), "mounted");
    assert!(v["read_only"].as_bool(false));
    assert_eq!(string(&v, "read_only_why"), "unclean");
}

/// The volume itself is clean, and the driver finds Windows' memory on it as it mounts.
#[test]
fn an_ntfs_drive_with_a_hibernated_windows_is_read_only_and_says_why() {
    for stick in [ntfs_stick(), dirty(ntfs_stick())] {
        let mut m = Drives::default();
        m.device(&stick);
        m.mounted_read_only("sda1", ReadOnlyWhy::Hibernated);
        let v = m.json(0);
        assert!(v["read_only"].as_bool(false));
        assert_eq!(string(&v, "read_only_why"), "hibernated");
    }
}

#[test]
fn a_write_protected_ntfs_stick_is_not_blamed_on_windows() {
    let mut m = Drives::default();
    let mut dev = dirty(ntfs_stick());
    dev.read_only = true;
    let a = m.device(&dev);
    assert_eq!(the_mount(&a).0, mount_options(FsType::Ntfs, true));
    m.mounted_read_only("sda1", ReadOnlyWhy::Unclean);
    let v = m.json(0);
    assert!(v["read_only"].as_bool(false));
    assert!(v.find(b"read_only_why").is_none());
}

/// The driver marks the volume while it is mounted for writing, and the kernel says "change" for it.
#[test]
fn an_ntfs_drive_in_use_is_not_called_unclean() {
    let mut m = Drives::default();
    m.device(&ntfs_stick());
    m.mounted("sda1");
    m.take_changed();
    let in_use = dirty(ntfs_stick());
    assert!(m.device(&in_use).is_empty());
    assert!(!m.take_changed());
    assert!(!m.id(NTFS_ID).read_only);

    let mut respawned = Drives::default();
    respawned.adopt_mounted(b"sda1", NTFS_ID.as_bytes(), Mounted::default());
    assert!(respawned.device(&in_use).is_empty());
    assert!(!respawned.id(NTFS_ID).read_only);

    let mut read_only = Drives::default();
    let hibernated = Mounted {
        read_only_why: Some(ReadOnlyWhy::Hibernated),
        ..Mounted::default()
    };
    read_only.adopt_mounted(b"sda1", NTFS_ID.as_bytes(), hibernated);
    assert!(read_only.device(&in_use).is_empty());
    assert!(read_only.id(NTFS_ID).read_only);
    assert_eq!(
        read_only.id(NTFS_ID).read_only_why,
        Some(ReadOnlyWhy::Hibernated)
    );
}

#[test]
fn an_ntfs_mount_takes_its_time_and_is_known_by_its_job() {
    let mut m = Drives::default();
    let first = the_mount(&m.device(&ntfs_stick())).1.expect("a job");
    assert!(first > 0);
    assert_eq!(m.state("sda1"), VolState::Checking);
    assert!(m.mount_awaited(b"sda1", first));
    assert!(!m.mount_awaited(b"sda1", first + 1));
    assert!(!m.mount_awaited(b"sdb1", first));
    // The driver marks the volume while the mount is under way: it is not unclean for that.
    assert!(m.device(&dirty(ntfs_stick())).is_empty());
    assert!(!m.id(NTFS_ID).read_only);

    // Pulled and put in again: the first mount's end is not the second one's.
    m.removed("sda1");
    assert!(!m.mount_awaited(b"sda1", first));
    let second = the_mount(&m.device(&ntfs_stick())).1.expect("a job");
    assert_ne!(second, first);
    assert!(!m.mount_awaited(b"sda1", first));
    assert!(m.mount_awaited(b"sda1", second));
    m.mounted("sda1");
    assert!(!m.mount_awaited(b"sda1", second));
    assert_eq!(m.state("sda1"), VolState::Mounted);
}

#[test]
fn only_an_ntfs_mount_has_a_job() {
    let mut m = Drives::default();
    let job = fsck_job(&m.device(&usb_part("sda1", FsType::Exfat, EXFAT_ID)));
    assert_eq!(the_mount(&m.checked(job, 0)).1, None);
}

#[test]
fn an_ntfs_drive_is_ejected_as_any_other() {
    let mut m = Drives::default();
    m.device(&ntfs_stick());
    m.mounted("sda1");
    let a = m.eject(NTFS_ID.as_bytes());
    assert!(matches!(a, Ok(VolAction::Unmount { .. })), "{a:?}");
}

#[test]
fn a_bitlocker_drive_is_never_mounted() {
    let mut m = Drives::default();
    let locked = usb_part("sda1", FsType::Bitlocker, "");
    assert!(m.device(&locked).is_empty());
    assert_eq!(m.state("sda1"), VolState::Unsupported);
    assert!(string(&m.json(0), "error").contains("BitLocker"));
}

#[test]
fn the_boot_cards_games_drive_is_never_ntfs() {
    let mut m = Drives::default();
    assert!(m.device(&games(FsType::Ntfs, NTFS_ID)).is_empty());
    assert_eq!(m.state("mmcblk1p5"), VolState::Unsupported);
}

#[test]
fn no_filesystem_or_no_serial() {
    let mut m = Drives::default();
    let raw = part("mmcblk2", 1, "", TYPE_BASIC_DATA);
    assert!(m.device(&raw).is_empty());
    assert_eq!(m.state("mmcblk2p1"), VolState::Unsupported);
    // The second is no twin of the first.
    for (n, name) in [(2, "mmcblk2p2"), (3, "mmcblk2p3")] {
        let zero = part("mmcblk2", n, "", TYPE_BASIC_DATA);
        let zero = with_fs(zero, FsType::Vfat, "0000-0000");
        assert!(m.device(&zero).is_empty());
        assert_eq!(m.state(name), VolState::NoId);
    }
}

#[test]
fn a_respawned_session_adopts_an_existing_mount() {
    let mut m = Drives::default();
    m.adopt_mounted(b"mmcblk2p1", b"AAAA-0001", Mounted::default());
    assert!(m.device(&slot2(FsType::Exfat, "AAAA-0001")).is_empty());
    assert_eq!(m.state("mmcblk2p1"), VolState::Mounted);
}

#[test]
fn a_drive_reformatted_while_in_is_remounted_under_its_new_id() {
    let mut m = Drives::default();
    m.device(&slot2(FsType::Vfat, FAT_ID));
    m.mounted("mmcblk2p1");
    let a = m.device(&slot2(FsType::Exfat, "4321-DCBA"));
    let unmounts: Vec<_> = a
        .iter()
        .filter_map(|a| match a {
            VolAction::Unmount { mount_point, .. } => Some(mount_point.as_str()),
            _ => None,
        })
        .collect();
    assert_eq!(unmounts, ["/storage/1234-ABCD"]);
    fsck_job(&a);
    assert_eq!(m.id("4321-DCBA").dev, b"mmcblk2p1");
}

// --- ext2/3/4 drives for Nano (OA-29) ----------------------------------------------------------

fn ext_drive() -> BlockDev {
    let linux = part("mmcblk2", 1, "", TYPE_LINUX_DATA);
    with_fs(linux, FsType::Ext4, EXT_ID)
}

fn ext_read_only() -> BlockDev {
    BlockDev {
        read_only: true,
        ..ext_drive()
    }
}

/// The drive put in and checked, and what mounts it.
#[track_caller]
fn checked_ext(m: &mut Drives) -> VolAction {
    let job = fsck_job(&m.device(&ext_drive()));
    let a = m.checked(job, 0);
    assert_mounts(&a, "mmcblk2p1");
    a[0].clone()
}

#[test]
fn only_writable_ext_drives_are_mounted_for_nano() {
    assert!(mounts_for_nano(FsType::Ext4, false));
    assert!(!mounts_for_nano(FsType::Ext4, true));
    assert!(!mounts_for_nano(FsType::Exfat, false));
    assert!(!mounts_for_nano(FsType::Vfat, false));

    let options = "noatime,nodev,nosuid,noexec,nosymfollow";
    let a = checked_ext(&mut Drives::default());
    let want = VolAction::Mount {
        dev: b"mmcblk2p1".into(),
        fs: FsType::Ext4,
        id: EXT_ID.into(),
        mount_point: format!("/storage/{EXT_ID}"),
        options: options.into(),
        for_nano: true,
        job: None,
    };
    assert_eq!(a, want);

    let a = Drives::default().device(&ext_read_only());
    assert_eq!(the_mount(&a), (&*format!("ro,{options}"), None, false));

    // A root Nano: mounted as they are.
    let a = checked_ext(&mut Drives(VolumeManager::new(false)));
    assert!(!the_mount(&[a]).2);
    let mut adopted = Drives(VolumeManager::new(false));
    adopted.adopt_mounted(b"mmcblk2p1", EXT_ID.as_bytes(), owned(Ownership::Idmapped));
    assert!(adopted.device(&ext_drive()).is_empty());
    assert_eq!(adopted.id(EXT_ID).ownership, None);

    let mut fat = Drives::default();
    assert!(!the_mount(&fat.device(&slot2(FsType::Vfat, FAT_ID))).2);
    fat.mounted("mmcblk2p1");
    assert!(fat.json(0).find(b"ownership").is_none());
}

fn owned(ownership: Ownership) -> Mounted {
    Mounted {
        ownership: Some(ownership),
        ..Mounted::default()
    }
}

#[test]
fn the_mounts_ownership_is_listed() {
    let mut m = Drives::default();
    checked_ext(&mut m);
    assert!(m.mounted_as("mmcblk2p1", Ownership::Idmapped).is_empty());
    assert_eq!(m.state("mmcblk2p1"), VolState::Mounted);
    assert_eq!(m.id(EXT_ID).ownership, Some(Ownership::Idmapped));
    assert_eq!(string(&m.json(0), "ownership"), "idmapped");
    // Ejected: nothing to say about ownership any more.
    m.eject(EXT_ID.as_bytes()).expect("an unmount");
    m.unmounted("mmcblk2p1");
    assert_eq!(m.id(EXT_ID).ownership, None);
    assert!(m.json(0).find(b"ownership").is_none());

    let mut failed = Drives::default();
    checked_ext(&mut failed);
    failed.not_mounted("mmcblk2p1", "Invalid argument");
    assert_eq!(failed.state("mmcblk2p1"), VolState::MountFailed);
    assert_eq!(failed.id(EXT_ID).ownership, None);

    assert_eq!(Ownership::Nano.name(), "nano");
    assert_eq!(Ownership::NeedsDecision.name(), "needs_decision");
}

#[test]
fn a_read_only_fallback_waits_for_the_users_decision() {
    let mut m = Drives::default();
    checked_ext(&mut m);
    m.mounted_as("mmcblk2p1", Ownership::NeedsDecision);
    assert_eq!(string(&m.json(0), "ownership"), "needs_decision");
    m.take_changed();

    let want = VolAction::TakeOwnership {
        dev: b"mmcblk2p1".into(),
        fs: FsType::Ext4,
        id: EXT_ID.into(),
        mount_point: format!("/storage/{EXT_ID}"),
        options: "noatime,nodev,nosuid,noexec,nosymfollow".into(),
    };
    assert_eq!(m.take_ownership(EXT_ID.as_bytes()), Ok(want));

    assert!(m.on_take_ownership_done(b"mmcblk2p1", Ok(())).is_empty());
    assert!(m.take_changed());
    assert_eq!(m.id(EXT_ID).ownership, Some(Ownership::Nano));
    assert_eq!(string(&m.json(0), "ownership"), "nano");
    // Asked again: nothing is pending now.
    assert!(not_taken(&m).contains("no ownership decision pending"));
}

/// Why the drive's top folder may not be taken.
#[track_caller]
fn not_taken(m: &Drives) -> String {
    m.take_ownership(EXT_ID.as_bytes()).expect_err("a refusal")
}

#[test]
fn take_ownership_is_refused_for_other_drives() {
    let mut m = Drives::default();
    assert_eq!(not_taken(&m), format!("no mounted drive {EXT_ID}"));
    checked_ext(&mut m); // being checked: not mounted yet
    not_taken(&m);
    m.mounted_as("mmcblk2p1", Ownership::Idmapped);
    assert!(not_taken(&m).contains("no ownership decision pending"));
}

#[test]
fn a_failed_take_ownership_keeps_the_read_only_mount_or_loses_it() {
    let failed = |why: &str, still_mounted| {
        Err(NotTaken {
            why: why.into(),
            still_mounted,
            fs_error: false,
        })
    };
    let mut m = Drives::default();
    checked_ext(&mut m);
    m.mounted_as("mmcblk2p1", Ownership::NeedsDecision);
    let why = "chown of the top folder: Read-only file system";
    m.on_take_ownership_done(b"mmcblk2p1", failed(why, true));
    assert_eq!(m.state("mmcblk2p1"), VolState::Mounted);
    assert_eq!(m.id(EXT_ID).ownership, Some(Ownership::NeedsDecision));
    assert_eq!(
        m.id(EXT_ID).error,
        "taking ownership failed: chown of the top folder: Read-only file system"
    );

    let why = "moving the mount: Device or resource busy";
    m.on_take_ownership_done(b"mmcblk2p1", failed(why, false));
    assert_eq!(m.state("mmcblk2p1"), VolState::MountFailed);
    assert_eq!(m.id(EXT_ID).ownership, None);
    // Its mount is gone, so pulling the card unmounts nothing.
    assert!(m.removed("mmcblk2p1").is_empty());

    // With a clone waiting, that one is used.
    let mut two = Drives::default();
    checked_ext(&mut two);
    two.mounted_as("mmcblk2p1", Ownership::NeedsDecision);
    let usb = usb_part("sda1", FsType::Ext4, EXT_ID);
    assert!(two.device(&usb).is_empty());
    let a = two.on_take_ownership_done(b"mmcblk2p1", failed("moving the mount: I/O error", false));
    fsck_job(&a);
    assert_eq!(dev_of(&a[0]), "sda1");
    assert_eq!(two.state("mmcblk2p1"), VolState::MountFailed);
}

#[test]
fn a_respawned_session_keeps_an_adopted_mounts_ownership() {
    use Ownership::*;
    let of = |fs_type: &str, mount_options: &str, super_options: &str| {
        let mount = MountInfo {
            mount_point: b"",
            mount_options: mount_options.as_bytes(),
            fs_type: fs_type.as_bytes(),
            source: b"",
            super_options: super_options.as_bytes(),
        };
        mount.ownership()
    };
    let base = "nosuid,nodev,noexec,noatime";
    assert_eq!(
        of("ext4", &format!("rw,{base},idmapped"), "rw"),
        Some(Idmapped)
    );
    let errors = "rw,errors=remount-ro";
    assert_eq!(
        of("ext4", &format!("ro,{base}"), errors),
        Some(NeedsDecision)
    );
    assert_eq!(of("ext4", &format!("rw,{base}"), "rw"), Some(Nano));
    assert_eq!(of("exfat", "ro,nosuid", "ro"), None);
    assert_eq!(of("ext4", "rw,noatime", errors), Some(Nano));
    // The superblock went read-only by itself: a filesystem error, whatever the mount says.
    let gone = of("ext4", "ro,nosuid,nodev", "ro,errors=remount-ro");
    assert_eq!(gone, Some(FsError));
    let idmapped = "rw,nosuid,nodev,idmapped";
    assert_eq!(of("ext4", idmapped, "ro"), Some(FsError));
    // From Linux 6.15 on ext4 leaves the superblock "rw" then and adds a word of its own.
    let emergency = "rw,errors=remount-ro,emergency_ro";
    assert_eq!(of("ext4", idmapped, emergency), Some(FsError));

    let adopts = |ownership, dev: &BlockDev| {
        let mut m = Drives::default();
        m.adopt_mounted(b"mmcblk2p1", EXT_ID.as_bytes(), owned(ownership));
        assert!(m.device(dev).is_empty());
        m
    };
    let m = adopts(NeedsDecision, &ext_drive());
    assert_eq!(m.state("mmcblk2p1"), VolState::Mounted);
    assert_eq!(m.id(EXT_ID).ownership, Some(NeedsDecision));
    assert!(m.take_ownership(EXT_ID.as_bytes()).is_ok());

    // A read-only device's drive was mounted "ro" as it always is: no decision to make.
    let read_only = adopts(NeedsDecision, &ext_read_only());
    assert_eq!(read_only.id(EXT_ID).ownership, None);

    // One whose filesystem went read-only since: reported as an error.
    let bad = adopts(FsError, &ext_drive());
    assert_eq!(bad.state("mmcblk2p1"), VolState::Mounted);
    assert_eq!(string(&bad.json(0), "ownership"), "fs_error");
    assert!(bad.id(EXT_ID).error.contains("read-only after an error"));
}

#[test]
fn lines_and_superblock_options() {
    let text = b"22 1 179:3 / / ro,relatime shared:1 - erofs /dev/mmcblk1p3 ro\n\
        40 22 8:1 / /storage/0b1c2d3e-0000-4000-8000-00000000abcd ro,nosuid,nodev,noexec,noatime shared:9 - \
        ext4 /dev/sda1 rw,errors=remount-ro\n\
        41 22 8:17 / /storage/AAAA-0001 rw,nosuid,nodev,noexec,noatime - vfat /dev/sdb1 rw,fmask=0022\n\
        garbage line\n\
        42 22 8:33 / /storage/B rw,nosuid,idmapped master:3 shared:4 - ext4 /dev/sdc1 ro,errors=remount-ro";
    let mut m = parse_mount_info(text);
    assert_eq!(m.len(), 4);
    assert_eq!(m[0].mount_point, b"/");
    assert_eq!(m[0].fs_type, b"erofs");
    let ext = format!("/storage/{EXT_ID}").into_bytes();
    let want = MountInfo {
        mount_point: &ext,
        mount_options: b"ro,nosuid,nodev,noexec,noatime",
        fs_type: b"ext4",
        source: b"/dev/sda1",
        super_options: b"rw,errors=remount-ro",
    };
    assert_eq!(m[1], want);
    assert_eq!(m[2].source, b"/dev/sdb1"); // no optional fields
    assert_eq!(m[3].mount_options, b"rw,nosuid,idmapped"); // two optional fields
    assert_eq!(m[3].super_options, b"ro,errors=remount-ro");
    assert!(!superblock_read_only_at(&m, &ext));
    assert!(superblock_read_only_at(&m, b"/storage/B"));
    assert!(!superblock_read_only_at(&m, b"/storage/none"));
    // The topmost mount at a point decides.
    m.push(m[1].clone());
    m[4].super_options = b"ro";
    assert!(superblock_read_only_at(&m, &ext));
    m[4].super_options = b"rw,errors=remount-ro,emergency_ro";
    assert!(superblock_read_only_at(&m, &ext));
    assert!(parse_mount_info(b"").is_empty());

    assert!(has_mount_option(b"rw,nosuid,idmapped", "idmapped"));
    assert!(has_mount_option(b"ro", "ro"));
    assert!(!has_mount_option(b"rw,errors=remount-ro", "ro"));
    assert!(!has_mount_option(b"", "ro"));
}

#[test]
fn a_declined_drive_stays_read_only_and_is_not_asked_again() {
    let set = |ids: &[&str]| -> BTreeSet<String> { ids.iter().map(|id| (*id).into()).collect() };
    // The saved list: one id per line; anything not shaped like an id is dropped.
    let ids = set(&[EXT_ID, FAT_ID]);
    let saved = kept_read_only_text(&ids);
    assert_eq!(saved, format!("{EXT_ID}\n{FAT_ID}\n"));
    assert_eq!(parse_kept_read_only(saved.as_bytes()), ids);
    let odd = format!("{EXT_ID}\n\n../etc\na b\n{FAT_ID}");
    assert_eq!(parse_kept_read_only(odd.as_bytes()), ids);
    assert!(parse_kept_read_only(b"").is_empty());
    assert_eq!(kept_read_only_text(&BTreeSet::new()), "");

    const ID: &[u8] = EXT_ID.as_bytes();
    let mut m = Drives::default();
    let none = m.keep_read_only(ID).expect_err("no drive");
    assert_eq!(none, format!("no mounted drive {EXT_ID}"));
    checked_ext(&mut m);
    m.mounted_as("mmcblk2p1", Ownership::NeedsDecision);
    m.take_changed();
    assert_eq!(m.keep_read_only(ID), Ok(()));
    assert!(m.take_changed());
    assert_eq!(*m.kept_read_only(), set(&[EXT_ID]));
    assert_eq!(m.id(EXT_ID).ownership, Some(Ownership::Declined));
    assert_eq!(string(&m.json(0), "ownership"), "declined");
    assert_eq!(m.keep_read_only(ID), Ok(())); // again: nothing changes
    assert!(!m.take_changed());

    // Pulled and inserted again: still declined, no question.
    m.removed("mmcblk2p1");
    checked_ext(&mut m);
    m.mounted_as("mmcblk2p1", Ownership::NeedsDecision);
    assert_eq!(m.id(EXT_ID).ownership, Some(Ownership::Declined));

    // The user asks after all: taken, and the decline is forgotten.
    let a = m.take_ownership(ID);
    assert!(matches!(a, Ok(VolAction::TakeOwnership { .. })), "{a:?}");
    m.on_take_ownership_done(b"mmcblk2p1", Ok(()));
    assert_eq!(m.id(EXT_ID).ownership, Some(Ownership::Nano));
    assert!(m.kept_read_only().is_empty());
    let none = m.keep_read_only(ID).expect_err("nothing to decide");
    assert!(none.contains("no ownership decision pending"));
    m.removed("mmcblk2p1");
    checked_ext(&mut m);
    m.mounted_as("mmcblk2p1", Ownership::NeedsDecision);
    assert_eq!(m.id(EXT_ID).ownership, Some(Ownership::NeedsDecision));

    // Declines kept from earlier sessions apply to mounts and to adopted mounts.
    let kept = || {
        let mut m = Drives::default();
        m.set_kept_read_only(set(&[EXT_ID]));
        m
    };
    let mut later = kept();
    checked_ext(&mut later);
    later.mounted_as("mmcblk2p1", Ownership::NeedsDecision);
    assert_eq!(later.id(EXT_ID).ownership, Some(Ownership::Declined));
    let mut respawned = kept();
    respawned.adopt_mounted(b"mmcblk2p1", ID, owned(Ownership::NeedsDecision));
    respawned.device(&ext_drive());
    assert_eq!(respawned.id(EXT_ID).ownership, Some(Ownership::Declined));
    // Only a pending decision becomes declined.
    let mut mapped = kept();
    checked_ext(&mut mapped);
    mapped.mounted_as("mmcblk2p1", Ownership::Idmapped);
    assert_eq!(mapped.id(EXT_ID).ownership, Some(Ownership::Idmapped));
    assert!(mapped.keep_read_only(ID).is_err());
}

#[test]
fn a_filesystem_gone_read_only_is_an_error_not_a_decision() {
    let mut m = Drives::default();
    checked_ext(&mut m);
    m.mounted_as("mmcblk2p1", Ownership::FsError);
    assert_eq!(m.state("mmcblk2p1"), VolState::Mounted);
    assert_eq!(string(&m.json(0), "ownership"), "fs_error");
    assert_eq!(
        m.id(EXT_ID).error,
        "the filesystem went read-only after an error; check it on a computer"
    );
    assert!(not_taken(&m).contains("read-only after an error"));
    assert!(m.keep_read_only(EXT_ID.as_bytes()).is_err());
    assert_eq!(Ownership::FsError.name(), "fs_error");
    assert_eq!(Ownership::Declined.name(), "declined");

    // Found while taking the top folder: the writable mount was refused because of it.
    let mut t = Drives::default();
    checked_ext(&mut t);
    t.mounted_as("mmcblk2p1", Ownership::NeedsDecision);
    let refused = NotTaken {
        why: "writable mount: Device or resource busy".into(),
        still_mounted: true,
        fs_error: true,
    };
    t.on_take_ownership_done(b"mmcblk2p1", Err(refused));
    assert_eq!(t.state("mmcblk2p1"), VolState::Mounted);
    assert_eq!(t.id(EXT_ID).ownership, Some(Ownership::FsError));
    assert!(t.id(EXT_ID).error.contains("read-only after an error"));
}

// --- devices still held, and labels --------------------------------------------------------------

/// A USB card reader keeps its device when the card is changed. The game still has a file of the card before open, so
/// that card's mount lives on: no check, no mount, and a copy elsewhere is used.
#[test]
fn a_drive_an_earlier_mount_still_holds_is_not_mounted() {
    let mut m = Drives::default();
    let usb = usb_part("sda1", FsType::Exfat, EXFAT_ID);
    let job = fsck_job(&m.device(&usb));
    m.take_changed();
    assert!(m.on_fsck_done(job, CheckEnd::StillHeld).is_empty());
    assert_eq!(m.state("sda1"), VolState::CheckFailed);
    assert_eq!(m.volume("sda1").error, STILL_HELD);
    assert!(m.take_changed());
    let copy = slot2(FsType::Vfat, EXFAT_ID);
    assert_mounts(&m.device(&copy), "mmcblk2p1");
    // Taken out and put in again, with the game closed: checked as ever.
    m.removed("mmcblk2p1");
    m.removed("sda1");
    fsck_job(&m.device(&usb));
}

/// An ext4 label has 16 bytes: five of these letters and the first byte of a sixth. A reader refuses a JSON file with
/// that byte in it, and Nano would then have no drive at all.
#[test]
fn a_label_cut_in_the_middle_of_a_letter_hides_no_drive() {
    let mut m = Drives::default();
    m.device(&games(FsType::Vfat, FAT_ID));
    let mut ext = usb_part("sda1", FsType::Ext4, EXT_ID);
    let letters = "\u{30b2}\u{30fc}\u{30e0}\u{30fc}\u{30e0}";
    ext.fs.label = [letters.as_bytes(), b"\xe3"].concat();
    m.device(&ext);
    let root = json::parse(&m.to_text(), Default::default()).expect("what a reader takes");
    let volumes = root["volumes"].elements();
    assert_eq!(volumes.len(), 2);
    assert_eq!(string(&volumes[0], "id"), FAT_ID);
    assert_eq!(string(&volumes[1], "label"), format!("{letters}\u{fffd}"));
}

// --- The disks that show nothing because of their partition table (volumes.json's wrong_table) ---

/// A partition the kernel shows from an older table: not where the card's own has it.
fn left_over(disk: &str, n: i32) -> BlockDev {
    let mut dev = with_fs(part(disk, n, "games", ""), FsType::Exfat, EXFAT_ID);
    dev.table = Table::Mbr;
    dev.where_listed = false;
    dev
}

#[test]
fn a_card_with_only_left_over_partitions_is_named_once() {
    let mut m = Drives::default();
    assert!(m.wrong_table().is_empty());
    assert!(m.to_json().find(b"wrong_table").is_none()); // a reader sees no difference on any other card
    m.device(&left_over("mmcblk2", 1));
    assert!(m.take_changed());
    m.device(&left_over("mmcblk2", 6));
    assert!(!m.take_changed()); // its second partition says nothing new
    m.device(&left_over("mmcblk2", 1));
    assert!(!m.take_changed()); // nor does another scan
    assert_eq!(m.wrong_table(), ["mmcblk2"]);
    let j = m.to_json();
    let want = Value::from(vec![Value::from("mmcblk2")]);
    assert_eq!(j["wrong_table"], want);
    assert!(j["volumes"].elements().is_empty());
}

#[test]
fn a_table_that_is_none_or_broken_counts_too() {
    let mut m = Drives::default();
    let mut dev = part("mmcblk2", 1, "games", "");
    dev.table = Table::None;
    m.device(&dev);
    assert_eq!(m.wrong_table(), ["mmcblk2"]);
}

#[test]
fn a_card_that_could_not_be_read_does_not() {
    let mut m = Drives::default();
    let mut dev = part("mmcblk2", 1, "games", "");
    dev.table = Table::Unread;
    assert!(!is_drive(&dev));
    m.device(&dev);
    assert!(m.wrong_table().is_empty());
}

#[test]
fn not_with_a_partition_that_is_listed_in_any_state() {
    // Whichever comes first.
    let both = [slot2(FsType::Vfat, FAT_ID), left_over("mmcblk2", 6)];
    for order in [[0, 1], [1, 0]] {
        let mut m = Drives::default();
        for n in order {
            m.device(&both[n]);
        }
        assert!(m.wrong_table().is_empty(), "{order:?}");
    }
    // One that is still being checked, and then failed: its own reason is the one to know.
    let mut m = Drives::default();
    let job = fsck_job(&m.device(&slot2(FsType::Exfat, FAT_ID)));
    m.device(&left_over("mmcblk2", 6));
    assert!(m.wrong_table().is_empty());
    m.on_fsck_done(job, CheckEnd::StillHeld);
    assert_eq!(m.state("mmcblk2p1"), VolState::CheckFailed);
    assert!(m.wrong_table().is_empty());
    // One with a filesystem Thimsy does not know.
    let mut n = Drives::default();
    n.device(&part("mmcblk2", 1, "", TYPE_BASIC_DATA));
    assert_eq!(n.state("mmcblk2p1"), VolState::Unsupported);
    n.device(&left_over("mmcblk2", 6));
    assert!(n.wrong_table().is_empty());
}

#[test]
fn another_disks_drive_does_not_hide_it() {
    let mut m = Drives::default();
    m.device(&games(FsType::Vfat, EXFAT_ID));
    m.device(&left_over("mmcblk2", 6));
    let mut usb = usb_part("sda1", FsType::Exfat, "4E21-0000");
    usb.table = Table::Mbr;
    usb.where_listed = false;
    m.device(&usb);
    assert_eq!(m.wrong_table(), ["mmcblk2", "sda"]);
}

#[test]
fn never_the_systems_own_disks() {
    let mut m = Drives::default();
    m.device(&left_over("mmcblk1", 6)); // the boot card
    let mut emmc = left_over("mmcblk0", 6);
    emmc.emmc = true;
    m.device(&emmc);
    assert!(m.wrong_table().is_empty());
    // Which one is the boot card is not known.
    m.on_device(&left_over("mmcblk2", 6), &BootDisk::default());
    assert!(m.wrong_table().is_empty());
}

/// Another system's card, all of it where its table has it: nothing is wrong with the table.
#[test]
fn not_for_partitions_that_are_never_drives() {
    let mut m = Drives::default();
    for part_type in ["00", "ef", "12", "27", "82", "8e", "fd"] {
        let mut dev = part("mmcblk2", 1, "", part_type);
        dev.table = Table::Mbr;
        assert!(!is_drive(&dev), "{part_type}");
        m.device(&dev);
        assert!(m.wrong_table().is_empty(), "{part_type}");
    }
    m.device(&part("mmcblk2", 2, "uboot", TYPE_LINUX_RESERVED));
    assert!(m.wrong_table().is_empty());
}

#[test]
fn a_card_taken_out_is_forgotten_and_named_again_when_it_is_back() {
    let mut m = Drives::default();
    m.device(&left_over("mmcblk2", 1));
    m.device(&left_over("mmcblk2", 6));
    m.take_changed();
    m.removed("mmcblk2p1");
    assert!(!m.take_changed());
    m.removed("mmcblk2p6");
    assert!(m.take_changed());
    assert!(m.wrong_table().is_empty());
    m.device(&left_over("mmcblk2", 6));
    assert!(m.take_changed());
    assert_eq!(m.wrong_table(), ["mmcblk2"]);
}
