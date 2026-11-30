//! Which drives are offered, how they are described, and the fingerprint
//! (plan 8.5, linux-cfw-flow 5.2).

use crate::drives::{self, classify, Bus, DriveHost, Needs, RawDisk, RawPartition};
use crate::error::{code_of, Code};

const GB: u64 = 1_000_000_000;

fn raw(bus: Bus, removable: bool, hotplug: bool, bytes: u64) -> RawDisk {
    RawDisk {
        path: "/dev/test".into(),
        bus,
        vendor: "Vendor".into(),
        model: "Model".into(),
        serial: "S1".into(),
        bytes,
        sector_bytes: 512,
        read_only: false,
        removable_media: removable,
        hotplug,
        card_reader: false,
        system: false,
        virtual_disk: false,
        table_id: "mbr:00000000".into(),
        partitions: vec![RawPartition {
            offset: 4 << 20,
            bytes: bytes - (4 << 20),
            filesystem: Some("fat32".into()),
            label: Some("NO NAME".into()),
        }],
        mounted: vec!["E:\\".into()],
        file: None,
    }
}

fn needs() -> Needs {
    Needs {
        min_bytes: 7 * GB,
        games_start: 2474 << 20,
    }
}

#[test]
fn sd_bus_is_a_card() {
    let d = classify(&raw(Bus::Sd, true, false, 32 * GB), false, Some(needs())).unwrap();
    assert_eq!(d.kind, "card");
    assert_eq!(d.confirm, "plain");
    assert_eq!(d.refused, None);
    assert_eq!(d.labels, ["NO NAME"]);
    assert_eq!(d.filesystems, ["fat32"]);
    assert_eq!(d.mounted, ["E:\\"]);
    assert_eq!(d.library, None);
}

#[test]
fn internal_sd_slot_is_a_card() {
    // A laptop's own SD slot: neither removable nor hot-plug, on SD.
    let d = classify(&raw(Bus::Sd, false, false, 32 * GB), false, None).unwrap();
    assert_eq!(d.kind, "card");
}

#[test]
fn usb_removable_is_card_or_flash() {
    let mut r = raw(Bus::Usb, true, true, 32 * GB);
    assert_eq!(classify(&r, false, None).unwrap().kind, "usb_flash");
    r.card_reader = true;
    assert_eq!(classify(&r, false, None).unwrap().kind, "card");
}

#[test]
fn usb_fixed_needs_typed() {
    let d = classify(&raw(Bus::Usb, false, true, 256 * GB), false, None).unwrap();
    assert_eq!(d.kind, "usb_disk");
    assert_eq!(d.confirm, "typed");
    assert_eq!(d.confirm_reason, Some("usb_disk"));
}

#[test]
fn over_512_gb_needs_typed() {
    let d = classify(&raw(Bus::Sd, true, false, 1000 * GB), false, None).unwrap();
    assert_eq!(d.confirm_reason, Some("large"));
    let d = classify(&raw(Bus::Sd, true, false, 512 * GB), false, None).unwrap();
    assert_eq!(d.confirm, "plain");
}

#[test]
fn foreign_filesystems_need_typed() {
    for fs in ["NTFS", "apfs", "hfs+", "ext4", "BitLocker"] {
        let mut r = raw(Bus::Sd, true, false, 32 * GB);
        r.partitions[0].filesystem = Some(fs.into());
        let d = classify(&r, false, None).unwrap();
        assert_eq!(d.confirm_reason, Some("filesystems"), "{fs}");
    }
}

#[test]
fn system_and_virtual_disks_never_listed() {
    for all in [false, true] {
        let mut r = raw(Bus::Usb, true, true, 32 * GB);
        r.system = true;
        assert!(classify(&r, all, None).is_none());
        let mut r = raw(Bus::Usb, true, true, 32 * GB);
        r.virtual_disk = true;
        assert!(classify(&r, all, None).is_none());
        assert!(classify(&raw(Bus::Virtual, true, true, GB), all, None).is_none());
    }
}

#[test]
fn internal_disks_never_listed_even_with_all() {
    for bus in [Bus::Nvme, Bus::Sata, Bus::Sas, Bus::Scsi, Bus::Ata, Bus::Raid, Bus::Pcie, Bus::Usb] {
        for all in [false, true] {
            let r = raw(bus, false, false, 512 * GB);
            assert!(classify(&r, all, None).is_none(), "{bus:?} all={all}");
        }
    }
}

#[test]
fn internal_buses_never_listed_whatever_their_flags() {
    // Windows calls a desktop's second SATA disk hot-pluggable when its port
    // has hot-plug on: it must never be offered.
    for bus in [Bus::Nvme, Bus::Sata, Bus::Sas, Bus::Scsi, Bus::Ata, Bus::Raid, Bus::Pcie] {
        for (removable, hotplug) in [(false, true), (true, false), (true, true)] {
            for all in [false, true] {
                let r = raw(bus, removable, hotplug, 64 * GB);
                assert!(
                    classify(&r, all, None).is_none(),
                    "{bus:?} removable={removable} hotplug={hotplug} all={all}"
                );
            }
        }
    }
}

#[test]
fn other_buses_only_with_all_and_typed() {
    for bus in [Bus::Thunderbolt, Bus::Firewire, Bus::Other] {
        let r = raw(bus, false, true, 64 * GB);
        assert!(classify(&r, false, None).is_none(), "{bus:?}");
        let d = classify(&r, true, None).unwrap();
        assert_eq!(d.kind, "other");
        assert_eq!(d.confirm, "typed");
        assert_eq!(d.confirm_reason, Some("other_bus"));
        // Not hot-plug and not removable: internal, never listed.
        assert!(classify(&raw(bus, false, false, 64 * GB), true, None).is_none());
    }
}

#[test]
fn read_only_and_too_small_are_refused() {
    let mut r = raw(Bus::Sd, true, false, 32 * GB);
    r.read_only = true;
    assert_eq!(classify(&r, false, Some(needs())).unwrap().refused, Some("read_only"));
    let r = raw(Bus::Sd, true, false, 4 * GB);
    assert_eq!(classify(&r, false, Some(needs())).unwrap().refused, Some("too_small"));
    // Without a device, size isn't judged.
    assert_eq!(classify(&r, false, None).unwrap().refused, None);
}

#[test]
fn library_at_games_start() {
    let mut r = raw(Bus::Sd, true, false, 32 * GB);
    r.partitions.push(RawPartition {
        offset: 2474 << 20,
        bytes: 29 * GB,
        filesystem: Some("exfat".into()),
        label: Some("THIMSY".into()),
    });
    let d = classify(&r, false, Some(needs())).unwrap();
    let lib = d.library.unwrap();
    assert_eq!(lib.offset, 2474 << 20);
    assert_eq!(lib.label.as_deref(), Some("THIMSY"));
    // Not at another offset, and not a FAT32 there.
    r.partitions[1].offset = 2475 << 20;
    assert!(classify(&r, false, Some(needs())).unwrap().library.is_none());
    r.partitions[1].offset = 2474 << 20;
    r.partitions[1].filesystem = Some("fat32".into());
    assert!(classify(&r, false, Some(needs())).unwrap().library.is_none());
}

#[test]
fn fingerprint_stable_and_changes_per_field() {
    let base = raw(Bus::Sd, true, false, 32 * GB);
    let fp = |r: &RawDisk| classify(r, true, None).unwrap().fingerprint;
    assert_eq!(fp(&base), fp(&base.clone()));
    let changes: Vec<Box<dyn Fn(&mut RawDisk)>> = vec![
        Box::new(|r| r.path = "/dev/other".into()),
        Box::new(|r| r.bus = Bus::Usb),
        Box::new(|r| r.vendor = "X".into()),
        Box::new(|r| r.model = "X".into()),
        Box::new(|r| r.serial = "X".into()),
        Box::new(|r| r.bytes += 512),
        Box::new(|r| r.sector_bytes = 4096),
        Box::new(|r| r.table_id = "mbr:00000001".into()),
        Box::new(|r| r.partitions[0].offset += 512),
    ];
    for (i, change) in changes.iter().enumerate() {
        let mut r = base.clone();
        r.removable_media = true;
        change(&mut r);
        assert_ne!(fp(&r), fp(&base), "change {i}");
    }
    // A label or a mount point isn't part of it.
    let mut r = base.clone();
    r.partitions[0].label = Some("OTHER".into());
    r.mounted.clear();
    assert_eq!(fp(&r), fp(&base));
}

#[test]
fn system_without_a_drive_layer_is_unsupported_host() {
    drives::test::DISKS.with(|d| *d.borrow_mut() = None);
    let err = drives::System.disks().unwrap_err();
    assert_eq!(code_of(&err).0, Code::UnsupportedHost);
}

#[test]
fn fake_drives_read_their_table_from_the_file() {
    let dir = tempfile::tempdir().unwrap();
    let file = super::linux::blank_card(dir.path(), "card.img", 16 << 20);
    let r = super::linux::disk(&file, 16 << 20);
    drives::test::DISKS.with(|d| *d.borrow_mut() = Some(vec![r.clone()]));
    let listed = drives::list(&drives::System, false, None).unwrap();
    drives::test::DISKS.with(|d| *d.borrow_mut() = None);
    assert_eq!(listed.len(), 1);
    assert_eq!(listed[0].kind, "card");
    assert!(listed[0].partitions.is_empty());
    // A blank card's fingerprint: no table.
    let blank = drives::fingerprint(&r, &crate::gpt::Summary::default());
    assert_eq!(listed[0].fingerprint, blank);
}

/// What [`drives::System`] lists for `r` (a fake drive) with `needs`.
fn listed_alone(r: &RawDisk, needs: Option<Needs>) -> Vec<drives::Drive> {
    drives::test::DISKS.with(|d| *d.borrow_mut() = Some(vec![r.clone()]));
    let listed = drives::list(&drives::System, false, needs);
    drives::test::DISKS.with(|d| *d.borrow_mut() = None);
    listed.unwrap()
}

#[test]
fn a_card_with_no_table_shows_the_games_drive_its_exfat_still_holds() {
    use super::linux::{blank_card, disk, label_games_drive, used_card, wipe_tables, MIB};
    let dir = tempfile::tempdir().unwrap();
    let (bytes, games) = (16 * MIB, 9 * MIB);
    let needs = Needs {
        min_bytes: bytes,
        games_start: games,
    };
    // A keep-mode write that stopped after its wipe: no table, the games
    // drive whole.
    let file = blank_card(dir.path(), "card.img", bytes);
    used_card(&file, bytes, games, true);
    label_games_drive(&file, bytes, games, "THIMSY");
    wipe_tables(&file, bytes);
    let r = disk(&file, bytes);
    let d = listed_alone(&r, Some(needs)).remove(0);
    assert!(d.partitions.is_empty());
    assert_eq!(
        d.library,
        Some(drives::Library {
            offset: games,
            bytes: bytes - MIB - games,
            label: Some("THIMSY".into()),
        })
    );
    // The fingerprint is a card's with no table: the games drive isn't in it.
    assert_eq!(d.fingerprint, drives::fingerprint(&r, &crate::gpt::Summary::default()));
    // Without a device there is no games start to look at.
    assert_eq!(listed_alone(&r, None)[0].library, None);
    // An exFAT without its up-case table is no games drive.
    let half = blank_card(dir.path(), "half.img", bytes);
    used_card(&half, bytes, games, false);
    wipe_tables(&half, bytes);
    assert_eq!(listed_alone(&disk(&half, bytes), Some(needs))[0].library, None);
    // Nor is a blank card.
    let blank = blank_card(dir.path(), "blank.img", bytes);
    assert_eq!(listed_alone(&disk(&blank, bytes), Some(needs))[0].library, None);
}
