//! The card write job and the assembler (linux-cfw-flow 5.4), on regular
//! files as cards, with targets that record what they do or fail on
//! purpose.

use super::linux::{
    blank_card, build, disk, label_games_drive, listed, read_file, reporter, used_card,
    used_disk, write_opts, Host, Op, CARD_BYTES, DEVICE, MIB,
};
use crate::cardwrite::{self, AssembleOptions, Exfat, Games, LibraryChoice, HOLD};
use crate::drives::{DriveHost, FileTarget, Target};
use crate::error::{code_of, drive_after_of, Code};
use crate::events::Event;
use crate::gpt;

const GAMES: u64 = 9 * MIB;
const IMAGE: u64 = 8 * MIB;
/// A card with room for a games drive (64 MiB or more after the games
/// start): the installer makes it.
const BIG: u64 = 80 * MIB;
/// Where the backup GPT starts on a card of `bytes`: its last 33 sectors.
fn backup_of(bytes: u64) -> u64 {
    bytes - 33 * 512
}

fn table_of(file: &std::path::Path) -> Option<gpt::Found> {
    let mut f = std::fs::File::open(file).unwrap();
    let bytes = f.metadata().unwrap().len();
    gpt::read(
        &mut |o, b| {
            b.copy_from_slice(&crate::util::read_at(&mut f, o, b.len())?);
            Ok(())
        },
        512,
        bytes,
    )
    .unwrap()
}

#[test]
fn writes_a_card_that_reads_back() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let host = Host::new(vec![disk(&card, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    assert_eq!(drive.library, None);
    let (rep, sink) = reporter();
    let r = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap();
    assert_eq!(r["ok"], true);
    assert_eq!(r["library"], "none");
    assert_eq!(r["verified"], true);
    assert_eq!(r["ejected"], true);
    assert_eq!(r["parts"], 5);
    assert_eq!(r["firmware_files"], 4);
    assert_eq!(
        r["guides"]["insert"][0]["title"],
        "Take the card out of this computer."
    );
    // Every part where the layout puts it.
    let d = b.cards.device(DEVICE).unwrap();
    for (_, offset, _, part) in b.cards.parts_of(d).unwrap() {
        let image = &b.images[&part.name];
        assert_eq!(&read_file(&card, offset, image.len()), image, "{}", part.name);
    }
    // The info partition: a FAT12 with the firmware in it.
    let info = read_file(&card, 6 * MIB, MIB as usize);
    assert_eq!(&info[43..54], b"THIMSY-INFO");
    assert_eq!(&info[54..62], b"FAT12   ");
    let fw = &b.firmware["rtw88/rtw8821c_fw.bin"];
    assert!(info.windows(fw.len()).any(|w| w == &fw[..]));
    // A partition table with the card's own random GUIDs (OA-9).
    let t = table_of(&card).unwrap();
    let names: Vec<&str> = t.table.entries.iter().map(|e| e.name.as_str()).collect();
    assert_eq!(names, ["uboot", "boot", "root", "data", "info"]);
    let pinned = &d.card.as_ref().unwrap().pinned_guids;
    assert_eq!(t.table.disk_guid.version(), 4);
    assert_ne!(t.table.disk_guid.to_string(), pinned.disk);
    assert_eq!(r["disk_guid"], t.table.disk_guid.to_string());
    for e in &t.table.entries {
        assert_eq!(e.guid.version(), 4);
    }
    gpt::check_vold(&t.table, "info").unwrap();
    // A 16 MiB card has under 64 MiB after the games start: no games drive,
    // as D60firstboot would make none, and the image's table, its backup at
    // the image's end.
    assert_eq!(r["games_drive"], "first_start");
    assert_eq!(t.alternate_lba, IMAGE / 512 - 1);
    assert_eq!(&read_file(&card, IMAGE - 512, 8), gpt::SIGNATURE);
    // The stages, in order.
    let stages: Vec<String> = sink
        .0
        .lock()
        .unwrap()
        .iter()
        .filter_map(|e| match e {
            Event::Stage { stage, .. } => Some(stage.clone()),
            _ => None,
        })
        .collect();
    assert_eq!(
        stages,
        [
            "check",
            "fetch_firmware",
            "unmount",
            "elevate",
            "probe",
            "write",
            "verify",
            "firmware",
            "finish",
            "eject"
        ]
    );
    // The drive as the engine left it: what a fresh listing now shows, its
    // new table and all.
    let after = listed(&host, &host.disks[0], &b.cards);
    assert_eq!(r["drive_after"]["path"], after.path.as_str());
    assert_eq!(r["drive_after"]["fingerprint"], after.fingerprint.as_str());
    assert_ne!(after.fingerprint, drive.fingerprint);
    assert!(sink.0.lock().unwrap().iter().any(
        |e| matches!(e, Event::Prompt { id, .. } if id == "allow_disk_access")
    ));
}

#[test]
fn first_mib_is_written_last_and_eject_comes_before_release() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let host = Host::new(vec![disk(&card, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep).unwrap();
    let writes = host.log.writes();
    // The wipe first, the first MiB last; nothing else below it: the boot
    // loader's start waited in memory.
    assert_eq!(writes.first(), Some(&(0, HOLD)));
    assert_eq!(writes.last(), Some(&(0, HOLD)));
    let low = writes.iter().filter(|(o, _)| *o < HOLD).count();
    assert_eq!(low, 2);
    // The backup table just before it.
    assert_eq!(writes[writes.len() - 2], (IMAGE - 33 * 512, 33 * 512));
    // The first MiB read back after it was written, then the eject while
    // the handle is still open.
    assert_eq!(host.log.reads().last(), Some(&(0, HOLD)));
    assert_eq!(host.log.ops().last(), Some(&Op::Eject));
}

fn stages_of(sink: &crate::events::MemorySink) -> Vec<String> {
    sink.0
        .lock()
        .unwrap()
        .iter()
        .filter_map(|e| match e {
            Event::Stage { stage, .. } => Some(stage.clone()),
            _ => None,
        })
        .collect()
}

#[test]
fn a_default_pack_goes_on_the_card_without_asking() {
    let mut b = build();
    let d = b.cards.devices.iter_mut().find(|d| d.id == DEVICE).unwrap();
    d.packs[0].default = true;
    b.cards.check().unwrap();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let host = Host::new(vec![disk(&card, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let r = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap();
    assert_eq!(r["firmware_files"], 5);
    assert_eq!(r["packs"], serde_json::json!(["usb-adapters"]));
    let info = read_file(&card, 6 * MIB, MIB as usize);
    let fw = &b.firmware["mediatek/mt7601u.bin"];
    assert!(info.windows(fw.len()).any(|w| w == &fw[..]));
}

#[test]
fn a_pack_that_doesnt_fit_is_refused_before_anything_is_downloaded() {
    let mut b = build();
    let d = b.cards.devices.iter_mut().find(|d| d.id == DEVICE).unwrap();
    // More than the 1 MiB info partition holds.
    d.packs[0].firmware[0].bytes = 2_000_000;
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let host = Host::new(vec![disk(&card, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let mut opts = write_opts(&drive, LibraryChoice::Unset);
    opts.packs = vec!["usb-adapters".into()];
    let (rep, sink) = reporter();
    let err = cardwrite::write(&b.cards, &opts, &host, &rep).unwrap_err();
    assert_eq!(code_of(&err).0, Code::BadInput, "{err:#}");
    assert!(format!("{err:#}").contains("usb-adapters"), "{err:#}");
    assert_eq!(stages_of(&sink), ["check"]);
    assert_eq!(*host.opened.borrow(), 0);
    assert!(host.log.ops().is_empty());
    assert!(read_file(&card, 0, MIB as usize).iter().all(|&x| x == 0));
    assert!(drive_after_of(&err).is_none());
    // A dry run says the same.
    opts.dry_run = true;
    let err = cardwrite::write(&b.cards, &opts, &host, &rep).unwrap_err();
    assert_eq!(code_of(&err).0, Code::BadInput);
    // Without the pack the card is written.
    opts.dry_run = false;
    opts.packs.clear();
    let r = cardwrite::write(&b.cards, &opts, &host, &rep).unwrap();
    assert_eq!(r["firmware_files"], 4);
}

#[test]
fn dry_run_touches_no_drive() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let host = Host::new(vec![disk(&card, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let mut opts = write_opts(&drive, LibraryChoice::Unset);
    opts.dry_run = true;
    let (rep, _) = reporter();
    let r = cardwrite::write(&b.cards, &opts, &host, &rep).unwrap();
    assert_eq!(r["dry_run"], true);
    assert!(r["plan"].as_array().unwrap().len() >= 7);
    assert_eq!(*host.opened.borrow(), 0);
    assert!(host.log.ops().is_empty());
    assert!(read_file(&card, 0, MIB as usize).iter().all(|&x| x == 0));
}

#[test]
fn a_changed_drive_is_refused_before_anything_is_written() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let host = Host::new(vec![disk(&card, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let mut opts = write_opts(&drive, LibraryChoice::Unset);
    opts.fingerprint = "0".repeat(64);
    let err = cardwrite::write(&b.cards, &opts, &host, &rep).unwrap_err();
    assert_eq!(code_of(&err).0, Code::DriveChanged);
    // Gone from the listing.
    let mut opts = write_opts(&drive, LibraryChoice::Unset);
    opts.drive = "/dev/elsewhere".into();
    let err = cardwrite::write(&b.cards, &opts, &host, &rep).unwrap_err();
    assert_eq!(code_of(&err).0, Code::DriveChanged);
    assert_eq!(*host.opened.borrow(), 0);
}

#[test]
fn read_only_and_too_small_cards() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let mut raw = disk(&card, CARD_BYTES);
    raw.read_only = true;
    let host = Host::new(vec![raw.clone()]);
    let drive = listed(&host, &raw, &b.cards);
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::DriveProtected);
    let small = blank_card(b.dir.path(), "small.img", 12 * MIB);
    let host = Host::new(vec![disk(&small, 12 * MIB)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::DriveTooSmall);
}

#[test]
fn a_handle_that_says_read_only_is_refused_before_any_write() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let mut host = Host::new(vec![disk(&card, CARD_BYTES)]);
    // The listing said writable; the lock switch moved since.
    host.faults.read_only = true;
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::DriveProtected);
    assert!(drive_after_of(&err).is_none());
    assert!(host.log.writes().is_empty());
}

#[test]
fn a_typed_drive_needs_its_size_confirmed() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    // A USB device that may be a card reader: typed.
    let mut raw = disk(&card, CARD_BYTES);
    raw.bus = crate::drives::Bus::Usb;
    raw.vendor = "Generic".into();
    raw.model = "Mass Storage Device".into();
    let host = Host::new(vec![raw]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    assert_eq!(drive.kind, "maybe");
    assert_eq!(drive.confirm, "typed");
    assert_eq!(drive.confirm_reason, Some("unsure"));
    let gb = crate::drives::whole_gb(CARD_BYTES);
    let (rep, _) = reporter();
    let mut opts = write_opts(&drive, LibraryChoice::Unset);
    for wrong in [None, Some(gb + 1)] {
        opts.confirm_size = wrong;
        let err = cardwrite::write(&b.cards, &opts, &host, &rep).unwrap_err();
        assert_eq!(code_of(&err).0, Code::BadInput, "{wrong:?}");
        assert_eq!(*host.opened.borrow(), 0);
    }
    // A dry run writes nothing and needs none.
    opts.confirm_size = None;
    opts.dry_run = true;
    cardwrite::write(&b.cards, &opts, &host, &rep).unwrap();
    opts.dry_run = false;
    opts.confirm_size = Some(gb);
    cardwrite::write(&b.cards, &opts, &host, &rep).unwrap();
    assert!(table_of(&card).is_some());
}

#[test]
fn an_empty_slot_or_a_device_that_doesnt_answer_is_never_written() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let (rep, _) = reporter();
    let mut no_card = disk(&card, CARD_BYTES);
    no_card.media = false;
    no_card.bytes = 0;
    let mut hung = disk(&card, CARD_BYTES);
    hung.probe = crate::drives::Probe::Timeout;
    for (raw, refused) in [(no_card, "no_card"), (hung, "not_responding")] {
        let host = Host::new(vec![raw]);
        let drive = listed(&host, &host.disks[0], &b.cards);
        assert_eq!(drive.refused, Some(refused));
        let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
            .unwrap_err();
        assert_eq!(code_of(&err).0, Code::DriveChanged, "{refused}");
        assert_eq!(*host.opened.borrow(), 0);
    }
}

#[test]
fn cards_without_512_byte_sectors_are_unsupported() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let (rep, _) = reporter();
    // The listing says 4096-byte sectors: refused before the card is opened.
    let mut raw = disk(&card, CARD_BYTES);
    raw.sector_bytes = 4096;
    let host = Host::new(vec![raw]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::UnsupportedHost, "{err:#}");
    assert_eq!(*host.opened.borrow(), 0);
    // The listing said 512 and the open handle says 4096: refused before
    // anything is written.
    let mut host = Host::new(vec![disk(&card, CARD_BYTES)]);
    host.faults.sector_bytes = Some(4096);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::UnsupportedHost, "{err:#}");
    assert!(host.log.writes().is_empty());
    assert!(drive_after_of(&err).is_none());
}

#[test]
fn whole_gb_rounds_as_the_app_shows_it() {
    assert_eq!(crate::drives::whole_gb(31_914_983_424), 32);
    assert_eq!(crate::drives::whole_gb(1_000_204_886_016), 1000);
    assert_eq!(crate::drives::whole_gb(499_999_999), 0);
    assert_eq!(crate::drives::whole_gb(500_000_000), 1);
    assert_eq!(crate::drives::whole_gb(u64::MAX), u64::MAX / 1_000_000_000);
}

#[test]
fn declined_permission() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let mut host = Host::new(vec![disk(&card, CARD_BYTES)]);
    host.decline = true;
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::ElevationDeclined);
    assert!(host.log.ops().is_empty());
}

#[test]
fn fake_capacity_stops_after_the_probe() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let mut host = Host::new(vec![disk(&card, CARD_BYTES)]);
    // It says 16 MiB and holds 12.
    host.faults.wraps_at = Some(12 * MIB);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::DriveFakeCapacity);
    assert!(drive_after_of(&err).is_some());
    // Nothing past the probe: no part, no table.
    let writes = host.log.writes();
    assert!(writes.iter().all(|(_, n)| *n == HOLD || *n == 64 << 10), "{writes:?}");
    assert!(table_of(&card).is_none());
}

/// The test host's target over a blank card of [`CARD_BYTES`] that keeps
/// only `real` bytes, wrapping every address above it around (None: all).
fn probe_target(dir: &std::path::Path, real: Option<u64>) -> (Host, Box<dyn Target>) {
    let card = blank_card(dir, "card.img", CARD_BYTES);
    let mut host = Host::new(vec![disk(&card, CARD_BYTES)]);
    host.faults.wraps_at = real;
    let (rep, _) = reporter();
    let t = host.open(&host.disks[0], &rep).unwrap();
    (host, t)
}

#[test]
fn the_probe_passes_a_real_card_and_zeroes_its_blocks() {
    let dir = tempfile::tempdir().unwrap();
    let (host, mut t) = probe_target(dir.path(), None);
    cardwrite::probe(t.as_mut(), HOLD, CARD_BYTES).unwrap();
    drop(t);
    let file = host.disks[0].file.clone().unwrap();
    assert!(read_file(&file, 0, CARD_BYTES as usize).iter().all(|&x| x == 0));
    // The first MiB was read back after the blocks were written.
    let reads = host.log.reads();
    let first_write = host.log.writes()[0];
    assert!(reads.contains(&(0, HOLD)));
    assert!(first_write.0 >= HOLD);
}

#[test]
fn the_probe_finds_a_card_that_wraps_onto_its_first_mib() {
    // It says 16 MiB and holds 15: the block at 15 MiB lands at 0, and
    // reads back at 15 MiB just as it was written.
    let dir = tempfile::tempdir().unwrap();
    let (_host, mut t) = probe_target(dir.path(), Some(15 * MIB));
    let err = cardwrite::probe(t.as_mut(), HOLD, CARD_BYTES).unwrap_err();
    assert_eq!(code_of(&err).0, Code::DriveFakeCapacity);
}

#[test]
fn the_probe_finds_a_card_that_drops_high_address_bits() {
    // It says 16 MiB and holds 8. Probing its top half, every block reads
    // back as written and none lands in the first MiB; each also shows 8 MiB
    // lower, where a card that drops its high address bits puts it.
    let dir = tempfile::tempdir().unwrap();
    let (_host, mut t) = probe_target(dir.path(), Some(8 * MIB));
    let err = cardwrite::probe(t.as_mut(), 8 * MIB, CARD_BYTES).unwrap_err();
    assert_eq!(code_of(&err).0, Code::DriveFakeCapacity);
}

#[test]
fn a_failure_during_the_wipe_says_how_the_card_was_left() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let mut host = Host::new(vec![disk(&card, CARD_BYTES)]);
    // The first MiB is zeroed; zeroing the last one fails.
    host.faults.fail_write_at = Some(CARD_BYTES - 10);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::WriteFailed);
    assert_eq!(host.log.writes().first(), Some(&(0, HOLD)));
    let after = drive_after_of(&err).expect("drive_after on a wipe error");
    let fresh = listed(&host, &host.disks[0], &b.cards);
    assert_eq!(after["fingerprint"], fresh.fingerprint.as_str());
}

#[test]
fn a_read_error_in_the_probe_is_the_card_failing_not_a_fake() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let mut host = Host::new(vec![disk(&card, CARD_BYTES)]);
    // The probe's block in the card's last MiB can't be read back.
    host.faults.fail_read_at = Some(CARD_BYTES - MIB + 100);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::VerifyFailed);
    assert!(drive_after_of(&err).is_some());
    assert!(table_of(&card).is_none());
}

#[test]
fn a_part_that_isnt_valid_zstd_is_a_damaged_download() {
    let b = build();
    // The root part's file, with bytes in its middle changed: the release's
    // size, a stream the decoder refuses (or decodes to other bytes).
    let file = b.part_file("root");
    let mut zst = std::fs::read(&file).unwrap();
    let mid = zst.len() / 2;
    for x in &mut zst[mid..mid + 16] {
        *x ^= 0xA5;
    }
    std::fs::write(&file, &zst).unwrap();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let host = Host::new(vec![disk(&card, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::HashMismatch, "{err:#}");
    assert!(drive_after_of(&err).is_some());
    assert!(table_of(&card).is_none());
}

#[test]
fn verify_failure_writes_no_table_and_a_retry_finds_the_card() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    // A card as sold: one FAT32 partition at 4 MiB in an MBR.
    let mut mbr = vec![0u8; 512];
    mbr[440..444].copy_from_slice(&0xC0FF_EE00u32.to_le_bytes());
    mbr[446 + 4] = 0x0C;
    mbr[446 + 8..446 + 12].copy_from_slice(&8192u32.to_le_bytes());
    mbr[446 + 12..446 + 16].copy_from_slice(&(((CARD_BYTES - 4 * MIB) / 512) as u32).to_le_bytes());
    mbr[510] = 0x55;
    mbr[511] = 0xAA;
    let mut f = std::fs::OpenOptions::new().write(true).open(&card).unwrap();
    crate::util::write_at(&mut f, 0, &mbr).unwrap();
    drop(f);
    let mut host = Host::new(vec![disk(&card, CARD_BYTES)]);
    // A byte of the root that reads back wrong.
    host.faults.flip_at = Some(3 * MIB + 10);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::VerifyFailed);
    assert!(table_of(&card).is_none());
    assert!(read_file(&card, 0, MIB as usize).iter().all(|&x| x == 0));
    // The error says how the card was left; a fresh listing agrees, so the
    // app keeps the pick and a retry passes the check.
    let after = drive_after_of(&err).unwrap();
    let fresh = listed(&host, &host.disks[0], &b.cards);
    assert_eq!(after["fingerprint"], fresh.fingerprint.as_str());
    assert_ne!(fresh.fingerprint, drive.fingerprint, "the wipe changed it");
    let good = Host::new(vec![disk(&card, CARD_BYTES)]);
    let mut opts = write_opts(&drive, LibraryChoice::Unset);
    opts.fingerprint = after["fingerprint"].as_str().unwrap().to_string();
    cardwrite::write(&b.cards, &opts, &good, &rep).unwrap();
    assert!(table_of(&card).is_some());
}

#[test]
fn a_damaged_part_leaves_no_table() {
    let b = build();
    // Another valid zstd file where the boot part should be.
    let other = zstd::encode_all(&super::linux::pattern(1000, 99)[..], 3).unwrap();
    std::fs::write(b.part_file("boot"), other).unwrap();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let host = Host::new(vec![disk(&card, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::HashMismatch);
    assert!(drive_after_of(&err).is_some());
    assert!(table_of(&card).is_none());
}

#[test]
fn a_damaged_firmware_file_stops_before_the_card_is_opened() {
    let b = build();
    let d = b.cards.device(DEVICE).unwrap();
    let url = d.firmware[0].urls[0].clone();
    let path = url.strip_prefix("file://").unwrap().to_string();
    std::fs::write(path, b"not the file").unwrap();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let host = Host::new(vec![disk(&card, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::HashMismatch);
    assert_eq!(*host.opened.borrow(), 0);
    assert!(drive_after_of(&err).is_none());
}

#[test]
fn keep_library_never_writes_at_or_past_games_start() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    used_card(&card, CARD_BYTES, GAMES, true);
    let host = Host::new(vec![used_disk(&card, CARD_BYTES, GAMES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    assert_eq!(drive.library.as_ref().unwrap().offset, GAMES);
    let before = read_file(&card, GAMES, (CARD_BYTES - MIB - GAMES) as usize);
    let (rep, _) = reporter();
    let r = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Keep), &host, &rep)
        .unwrap();
    assert_eq!(r["library"], "kept");
    assert!(r["guides"]["first_boot"][0]["title"]
        .as_str()
        .unwrap()
        .contains("keeps it"));
    // Only the old backup table at the card's end is written past the games
    // start; the games drive itself is as it was.
    let old_backup = CARD_BYTES - 33 * 512;
    for (o, n) in host.log.writes() {
        assert!(o + n <= GAMES || o >= old_backup, "a write at {o}+{n}");
    }
    assert_eq!(
        read_file(&card, GAMES, (CARD_BYTES - MIB - GAMES) as usize),
        before
    );
    // The card's new table adopts the kept drive as D60firstboot would:
    // entry 6 over its exFAT, basic data, and info retired.
    assert_eq!(r["games_drive"], "kept");
    let t = table_of(&card).unwrap();
    assert_kept_entry(&t, CARD_BYTES - MIB - GAMES);
    assert_eq!(t.alternate_lba, CARD_BYTES / 512 - 1);
}

/// `t` has the kept games drive as entry 6 (`bytes` from the games start)
/// and info typed Linux reserved.
fn assert_kept_entry(t: &gpt::Found, bytes: u64) {
    let names: Vec<&str> = t.table.entries.iter().map(|e| e.name.as_str()).collect();
    assert_eq!(names, ["uboot", "boot", "root", "data", "info", "games"]);
    let games = &t.table.entries[5];
    assert_eq!(games.type_guid.to_string(), gpt::BASIC_DATA);
    assert_eq!(games.first_lba * 512, GAMES);
    assert_eq!((games.last_lba + 1) * 512, GAMES + bytes);
    assert_eq!(games.guid.version(), 4);
    assert_eq!(t.table.entries[4].type_guid.to_string(), gpt::LINUX_RESERVED);
    gpt::check_vold(&t.table, "games").unwrap();
}

#[test]
fn a_failed_keep_run_leaves_the_games_drive_and_the_retry_keeps_it() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    used_card(&card, CARD_BYTES, GAMES, true);
    label_games_drive(&card, CARD_BYTES, GAMES, "THIMSY");
    let games = (CARD_BYTES - MIB - GAMES) as usize;
    let before = read_file(&card, GAMES, games);
    let mut host = Host::new(vec![used_disk(&card, CARD_BYTES, GAMES)]);
    // Writing the root part fails, after the wipe and the probe.
    host.faults.fail_write_at = Some(3 * MIB + 200_000);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Keep), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::WriteFailed, "{err:#}");
    assert!(table_of(&card).is_none());
    assert_eq!(read_file(&card, GAMES, games), before);
    // No table now, but a fresh listing finds the games drive by its exFAT,
    // with the fingerprint the error gave.
    let fresh = listed(&host, &host.disks[0], &b.cards);
    let after = drive_after_of(&err).unwrap();
    assert_eq!(after["fingerprint"], fresh.fingerprint.as_str());
    assert!(fresh.partitions.is_empty());
    let lib = fresh.library.clone().expect("the games drive, by its exFAT");
    assert_eq!(lib.offset, GAMES);
    assert_eq!(lib.bytes, CARD_BYTES - MIB - GAMES);
    assert_eq!(lib.label.as_deref(), Some("THIMSY"));
    // The retry keeps it, and writes nothing at or past the games start
    // but the new backup table in the card's last sectors.
    let good = Host::new(vec![used_disk(&card, CARD_BYTES, GAMES)]);
    let r = cardwrite::write(&b.cards, &write_opts(&fresh, LibraryChoice::Keep), &good, &rep)
        .unwrap();
    assert_eq!(r["library"], "kept");
    assert!(!good.log.writes().is_empty());
    for (o, n) in good.log.writes() {
        assert!(o + n <= GAMES || o >= backup_of(CARD_BYTES), "a write at {o}+{n}");
    }
    assert_eq!(read_file(&card, GAMES, games), before);
    assert_kept_entry(&table_of(&card).unwrap(), games as u64);
}

#[test]
fn erase_library_wipes_the_games_start() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    used_card(&card, CARD_BYTES, GAMES, true);
    let host = Host::new(vec![used_disk(&card, CARD_BYTES, GAMES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let r = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Erase), &host, &rep)
        .unwrap();
    assert_eq!(r["library"], "erased");
    assert!(read_file(&card, GAMES, MIB as usize).iter().all(|&x| x == 0));
    // The probe reached past the image this time.
    assert!(host.log.writes().iter().any(|(o, _)| *o >= GAMES + MIB && *o < CARD_BYTES - MIB));
}

#[test]
fn keep_needs_a_complete_games_drive_and_a_choice() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    used_card(&card, CARD_BYTES, GAMES, false);
    let host = Host::new(vec![used_disk(&card, CARD_BYTES, GAMES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Keep), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::DriveChanged);
    assert!(host.log.writes().is_empty());
    // A card with a games drive needs --keep-library or --erase-library.
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::BadInput);
    // And one without has none to keep.
    let blank = blank_card(b.dir.path(), "blank.img", CARD_BYTES);
    let host = Host::new(vec![disk(&blank, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Keep), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::BadInput);
}

#[test]
fn eject_failure_is_ejected_false_not_an_error() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let mut host = Host::new(vec![disk(&card, CARD_BYTES)]);
    host.faults.eject_fails = true;
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let r = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap();
    assert_eq!(r["ejected"], false);
    assert_eq!(
        r["guides"]["insert"][0]["title"],
        "Eject the card in your computer's file manager, then take it out."
    );
}

#[test]
fn keep_in_caches_and_a_second_card_downloads_nothing() {
    let b = build();
    let ws = tempfile::tempdir().unwrap();
    let first = blank_card(b.dir.path(), "one.img", CARD_BYTES);
    let host = Host::new(vec![disk(&first, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let mut opts = write_opts(&drive, LibraryChoice::Unset);
    opts.keep_in = Some(ws.path().to_path_buf());
    cardwrite::write(&b.cards, &opts, &host, &rep).unwrap();
    // The release's files are gone; the kept copy writes the next card.
    for p in &b.cards.parts {
        std::fs::remove_file(b.dir.path().join(&p.file)).unwrap();
    }
    let second = blank_card(b.dir.path(), "two.img", CARD_BYTES);
    let host = Host::new(vec![disk(&second, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let mut opts = write_opts(&drive, LibraryChoice::Unset);
    opts.keep_in = Some(ws.path().to_path_buf());
    cardwrite::write(&b.cards, &opts, &host, &rep).unwrap();
    assert!(table_of(&second).is_some());
}

#[test]
fn keep_in_downloads_every_part_before_the_card_is_opened() {
    let b = build();
    let ws = tempfile::tempdir().unwrap();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    // The permission prompt is declined: the run stops as the card would be
    // opened, and by then every part and bmap is in the cache.
    let mut host = Host::new(vec![disk(&card, CARD_BYTES)]);
    host.decline = true;
    let drive = listed(&host, &host.disks[0], &b.cards);
    let mut opts = write_opts(&drive, LibraryChoice::Unset);
    opts.keep_in = Some(ws.path().to_path_buf());
    let (rep, sink) = reporter();
    let err = cardwrite::write(&b.cards, &opts, &host, &rep).unwrap_err();
    assert_eq!(code_of(&err).0, Code::ElevationDeclined);
    let cache = ws.path().join("cache").join("linux");
    for p in &b.cards.parts {
        let part = cache.join(cardwrite::cached_as(&p.sha256, &p.file));
        assert_eq!(std::fs::metadata(&part).unwrap().len(), p.bytes, "{}", p.file);
        assert!(cache.join(cardwrite::cached_as(&p.bmap.sha256, &p.bmap.file)).is_file());
    }
    let stages: Vec<String> = sink
        .0
        .lock()
        .unwrap()
        .iter()
        .filter_map(|e| match e {
            Event::Stage { stage, .. } => Some(stage.clone()),
            _ => None,
        })
        .collect();
    assert_eq!(stages, ["check", "fetch_firmware", "download", "unmount", "elevate"]);
}

#[test]
fn keep_in_without_room_is_not_enough_space() {
    let b = build();
    let ws = tempfile::tempdir().unwrap();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let host = Host::new(vec![disk(&card, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let mut opts = write_opts(&drive, LibraryChoice::Unset);
    opts.keep_in = Some(ws.path().to_path_buf());
    let (rep, _) = reporter();
    let full = crate::disk::Probe {
        free: 10,
        fat32: false,
    };
    crate::disk::test::PROBE.with(|p| *p.borrow_mut() = Some(Ok(full)));
    let err = cardwrite::write(&b.cards, &opts, &host, &rep);
    crate::disk::test::PROBE.with(|p| *p.borrow_mut() = None);
    assert_eq!(code_of(&err.unwrap_err()).0, Code::NotEnoughSpace);
    assert_eq!(*host.opened.borrow(), 0);
}

#[test]
fn a_dry_run_with_a_kept_copy_locks_the_workspace() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let host = Host::new(vec![disk(&card, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let ws = tempfile::tempdir().unwrap();
    let mut opts = write_opts(&drive, LibraryChoice::Unset);
    opts.keep_in = Some(ws.path().to_path_buf());
    opts.dry_run = true;
    let (rep, _) = reporter();
    // Another task holds the workspace: its cache isn't touched.
    let held = crate::job::lock_workspace(ws.path()).unwrap();
    let err = cardwrite::write(&b.cards, &opts, &host, &rep).unwrap_err();
    assert_eq!(code_of(&err).0, Code::Busy);
    drop(held);
    // Without it the dry run goes on; it takes no drive lock.
    let _drive = cardwrite::lock_drive(&drive.path).unwrap();
    let r = cardwrite::write(&b.cards, &opts, &host, &rep).unwrap();
    assert_eq!(r["dry_run"], true);
    assert_eq!(*host.opened.borrow(), 0);
}

#[test]
fn stale_temporary_downloads_are_removed() {
    let temp = tempfile::tempdir().unwrap();
    let now = 10 * 24 * 3600;
    let made = |name: String| {
        let p = temp.path().join(name);
        std::fs::create_dir(&p).unwrap();
        std::fs::write(p.join("part.zst"), b"x").unwrap();
        p
    };
    // Its process has ended.
    let ended = made(format!("thimsy-card-111-{now}"));
    // Made more than a day ago.
    let old = made(format!("thimsy-card-222-{}", now - 2 * 24 * 3600));
    // A run going on now.
    let live = made(format!("thimsy-card-222-{}", now - 60));
    // Not one of the runs' folders.
    let other = made("thimsy-card-notes".to_string());
    // A file, not a folder.
    let file = temp.path().join("thimsy-card-111-5");
    std::fs::write(&file, b"x").unwrap();
    cardwrite::remove_stale_downloads(temp.path(), now, &|pid| pid == 222);
    assert!(!ended.exists());
    assert!(!old.exists());
    assert!(live.join("part.zst").exists());
    assert!(other.exists());
    assert!(file.exists());
}

#[test]
fn two_runs_on_one_drive_are_busy() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let host = Host::new(vec![disk(&card, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let _held = cardwrite::lock_drive(&drive.path).unwrap();
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::Busy);
}

#[test]
fn a_kept_copy_locks_the_drive_too() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let host = Host::new(vec![disk(&card, CARD_BYTES)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let _held = cardwrite::lock_drive(&drive.path).unwrap();
    let ws = tempfile::tempdir().unwrap();
    let mut opts = write_opts(&drive, LibraryChoice::Unset);
    opts.keep_in = Some(ws.path().to_path_buf());
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &opts, &host, &rep).unwrap_err();
    assert_eq!(code_of(&err).0, Code::Busy);
    assert_eq!(*host.opened.borrow(), 0);
}

#[test]
fn fake_drives_of_different_files_have_different_paths() {
    let dir = tempfile::tempdir().unwrap();
    let other = tempfile::tempdir().unwrap();
    let one = blank_card(dir.path(), "card.img", MIB);
    let two = blank_card(other.path(), "card.img", MIB);
    assert_ne!(disk(&one, MIB).path, disk(&two, MIB).path);
    assert_eq!(disk(&one, MIB).path, disk(&one, MIB).path);
}

#[test]
fn drive_locks_live_in_the_user_state_folder() {
    use std::ffi::OsString;
    use std::path::Path;
    fn env<'a>(vars: &'a [(&'a str, &'a str)]) -> impl Fn(&str) -> Option<OsString> + 'a {
        move |k| {
            vars.iter()
                .find(|(n, _)| *n == k)
                .map(|(_, v)| OsString::from(v))
        }
    }
    let dir = |os: &str, vars: &[(&str, &str)]| cardwrite::state_dir(os, &env(vars));
    assert_eq!(
        dir("windows", &[("LOCALAPPDATA", "/la"), ("HOME", "/h")]),
        Some(Path::new("/la").join("Thimsy Installer"))
    );
    assert_eq!(
        dir("macos", &[("HOME", "/h")]),
        Some(
            Path::new("/h")
                .join("Library")
                .join("Application Support")
                .join("Thimsy Installer")
        )
    );
    let state = std::env::temp_dir().join("state");
    let state_s = state.to_str().unwrap();
    assert_eq!(
        dir("linux", &[("HOME", "/h"), ("XDG_STATE_HOME", state_s)]),
        Some(state.join("thimsy-installer"))
    );
    // A relative XDG_STATE_HOME is ignored, as the spec says.
    assert_eq!(
        dir("linux", &[("HOME", "/h"), ("XDG_STATE_HOME", "rel")]),
        Some(Path::new("/h").join(".local").join("state").join("thimsy-installer"))
    );
    assert_eq!(dir("linux", &[]), None);
}

#[test]
fn assemble_refuses_an_out_path_that_isnt_a_regular_file() {
    let b = build();
    let (rep, _) = reporter();
    let opts = AssembleOptions {
        device: DEVICE.into(),
        out: b.dir.path().to_path_buf(),
        pinned_guids: true,
        firmware: false,
    };
    let err = cardwrite::assemble(&b.cards, &opts, &rep).unwrap_err();
    assert_eq!(code_of(&err).0, Code::BadInput);
    // A link, even to a file that doesn't exist yet.
    #[cfg(unix)]
    {
        let link = b.dir.path().join("link.img");
        std::os::unix::fs::symlink(b.dir.path().join("missing.img"), &link).unwrap();
        let opts = AssembleOptions {
            device: DEVICE.into(),
            out: link,
            pinned_guids: true,
            firmware: false,
        };
        let err = cardwrite::assemble(&b.cards, &opts, &rep).unwrap_err();
        assert_eq!(code_of(&err).0, Code::BadInput);
    }
    // A Windows disk, by its device path.
    #[cfg(windows)]
    {
        let opts = AssembleOptions {
            device: DEVICE.into(),
            out: std::path::PathBuf::from(r"\\.\PhysicalDrive99"),
            pinned_guids: true,
            firmware: false,
        };
        let err = cardwrite::assemble(&b.cards, &opts, &rep).unwrap_err();
        assert_eq!(code_of(&err).0, Code::BadInput);
    }
}

#[test]
fn device_paths_are_windows_disks_not_files() {
    use std::path::Path;
    for p in [
        r"\\.\PhysicalDrive1",
        "//./PhysicalDrive1",
        r"\\?\C:\card.img",
        r"\\?\Volume{0}",
    ] {
        assert!(cardwrite::device_namespace(Path::new(p)), "{p}");
    }
    for p in ["C:\\card.img", "card.img", "/tmp/card.img", r"\\server\share\card.img"] {
        assert!(!cardwrite::device_namespace(Path::new(p)), "{p}");
    }
}

#[test]
fn assembled_image_is_the_same_bytes_every_time() {
    let b = build();
    let (rep, _) = reporter();
    let assemble = |name: &str, firmware: bool| {
        let out = b.dir.path().join(name);
        let opts = AssembleOptions {
            device: DEVICE.into(),
            out: out.clone(),
            pinned_guids: true,
            firmware,
        };
        (cardwrite::assemble(&b.cards, &opts, &rep).unwrap(), out)
    };
    let (one, out) = assemble("one.img", false);
    let (two, _) = assemble("two.img", false);
    assert_eq!(one["sha256"], two["sha256"]);
    assert_eq!(one["bytes"], IMAGE);
    assert_eq!(std::fs::metadata(&out).unwrap().len(), IMAGE);
    let d = b.cards.device(DEVICE).unwrap();
    let pinned = &d.card.as_ref().unwrap().pinned_guids;
    let t = table_of(&out).unwrap();
    assert_eq!(t.table.disk_guid.to_string(), pinned.disk);
    assert_eq!(t.table.entries[2].guid.to_string(), pinned.entries["root"]);
    // The image only, as genimage makes it: no games drive, info basic
    // data, the backup GPT at the image's end.
    assert_eq!(t.table.entries.len(), 5);
    assert_eq!(t.table.entries[4].type_guid.to_string(), gpt::BASIC_DATA);
    assert_eq!(t.alternate_lba, IMAGE / 512 - 1);
    assert!(one.get("games_drive").is_none());
    // Without firmware the info partition has the README and an empty
    // firmware folder, as genimage's image does; with it, more.
    let (with, _) = assemble("three.img", true);
    assert_ne!(with["sha256"], one["sha256"]);
    assert_eq!(with["firmware_files"], 4);
}

/// The exFAT at the games start of `file`, a card of `bytes`, as the card
/// writer (and D60firstboot) checks it.
fn games_volume(file: &std::path::Path, bytes: u64) -> Option<Exfat> {
    let mut t = FileTarget::open_read(file, bytes, 512).unwrap();
    cardwrite::exfat_volume(&mut t, GAMES).unwrap()
}

#[test]
fn a_card_gets_its_games_drive_before_the_first_start() {
    let b = build();
    let card = blank_card(b.dir.path(), "big.img", BIG);
    let host = Host::new(vec![disk(&card, BIG)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, sink) = reporter();
    let r = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap();
    assert_eq!(r["games_drive"], "made");
    let end = backup_of(BIG);
    let bytes = end - GAMES;
    // Entry 6, games, from the games start to the card's last usable
    // sector, Microsoft basic data, attributes zero; info Linux reserved:
    // what D60firstboot leaves, so it finds entry 6 basic data and named
    // games ("games is done") and info already retired.
    let t = table_of(&card).unwrap();
    assert_kept_entry(&t, bytes);
    assert_eq!(t.last_usable, end / 512 - 1);
    for e in &t.table.entries {
        assert_eq!(e.guid.version(), 4, "{}", e.name);
    }
    let attributes = read_file(&card, 2 * 512 + 5 * 128 + 48, 8);
    assert!(attributes.iter().all(|&x| x == 0));
    // The backup GPT at the card's end, not the image's.
    assert_eq!(t.alternate_lba, BIG / 512 - 1);
    assert_eq!(&read_file(&card, BIG - 512, 8), gpt::SIGNATURE);
    // A complete exFAT labelled THIMSY over all of it.
    assert_eq!(
        games_volume(&card, BIG),
        Some(Exfat {
            bytes,
            label: Some("THIMSY".into()),
        })
    );
    // The image's own parts are where they were.
    let d = b.cards.device(DEVICE).unwrap();
    for (_, offset, _, part) in b.cards.parts_of(d).unwrap() {
        let image = &b.images[&part.name];
        assert_eq!(&read_file(&card, offset, image.len()), image, "{}", part.name);
    }
    // The games drive is made in the finish stage: its backup boot region,
    // then its main one, then the backup table, then the first MiB.
    assert_eq!(stages_of(&sink).last().map(String::as_str), Some("eject"));
    let writes = host.log.writes();
    let n = writes.len();
    assert_eq!(writes[n - 1], (0, HOLD));
    assert_eq!(writes[n - 2], (end, 33 * 512));
    assert_eq!(writes[n - 3], (GAMES, 12 * 512));
    assert_eq!(writes[n - 4], (GAMES + 12 * 512, 12 * 512));
    // The plan says so; the first start only finds it.
    let plan: Vec<&str> = r["plan"]
        .as_array()
        .unwrap()
        .iter()
        .map(|l| l.as_str().unwrap())
        .collect();
    assert!(plan
        .iter()
        .any(|l| l.contains("games: the games drive, exFAT THIMSY, made now")));
    assert!(plan
        .iter()
        .any(|l| l.contains("info:") && l.contains("Linux reserved")));
    assert!(plan
        .iter()
        .any(|l| l.trim_start().starts_with(&end.to_string())));
    assert_eq!(
        r["guides"]["first_boot"][0]["title"],
        "The first start finds your games drive and keeps it."
    );
    // The listing after it: the table just written.
    let after = listed(&host, &host.disks[0], &b.cards);
    assert_eq!(r["drive_after"]["fingerprint"], after.fingerprint.as_str());
    assert_eq!(after.partitions.len(), 6);
    assert_eq!(after.partitions[5].offset, GAMES);
}

#[test]
fn a_dry_run_plans_the_games_drive_and_writes_nothing() {
    let b = build();
    let card = blank_card(b.dir.path(), "big.img", BIG);
    let host = Host::new(vec![disk(&card, BIG)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let mut opts = write_opts(&drive, LibraryChoice::Unset);
    opts.dry_run = true;
    let (rep, _) = reporter();
    let r = cardwrite::write(&b.cards, &opts, &host, &rep).unwrap();
    assert_eq!(r["games_drive"], "made");
    let plan = r["plan"].to_string();
    assert!(plan.contains("made now"), "{plan}");
    assert!(host.log.ops().is_empty());
    assert!(read_file(&card, GAMES, MIB as usize).iter().all(|&x| x == 0));
}

#[test]
fn a_cut_format_leaves_no_table_and_no_games_drive() {
    let b = build();
    let card = blank_card(b.dir.path(), "big.img", BIG);
    let mut host = Host::new(vec![disk(&card, BIG)]);
    // The games drive's cluster heap starts 2 MiB in: its allocation bitmap
    // can't be written.
    host.faults.fail_write_at = Some(GAMES + 2 * MIB + 100);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::WriteFailed, "{err:#}");
    assert!(drive_after_of(&err).is_some());
    assert!(table_of(&card).is_none());
    // Its boot regions come last, so there is no exFAT for a retry to keep.
    assert_eq!(games_volume(&card, BIG), None);
    let fresh = listed(&host, &host.disks[0], &b.cards);
    assert_eq!(fresh.library, None);
}

#[test]
fn a_card_written_again_keeps_the_games_drive_the_installer_made() {
    let b = build();
    let card = blank_card(b.dir.path(), "big.img", BIG);
    let host = Host::new(vec![disk(&card, BIG)]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    let (rep, _) = reporter();
    cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep).unwrap();
    let end = backup_of(BIG);
    let bytes = end - GAMES;
    // Something on the games drive, as the user would put there.
    {
        let mut f = std::fs::OpenOptions::new().write(true).open(&card).unwrap();
        crate::util::write_at(&mut f, GAMES + 40 * MIB, &[0x5A; 4096]).unwrap();
    }
    let before = crate::util::sha256_hex(&read_file(&card, GAMES, bytes as usize));
    // The drive layer reports the games partition as exFAT.
    let mut raw = disk(&card, BIG);
    raw.partitions = vec![crate::drives::RawPartition {
        offset: GAMES,
        bytes,
        filesystem: Some("exfat".into()),
        label: Some("THIMSY".into()),
    }];
    let again = Host::new(vec![raw]);
    let drive = listed(&again, &again.disks[0], &b.cards);
    assert_eq!(drive.library.as_ref().map(|l| l.offset), Some(GAMES));
    let r = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Keep), &again, &rep)
        .unwrap();
    assert_eq!(r["library"], "kept");
    assert_eq!(r["games_drive"], "kept");
    // Nothing written inside it: only below it, and the backup table after.
    for (o, n) in again.log.writes() {
        assert!(o + n <= GAMES || o >= end, "a write at {o}+{n}");
    }
    assert_eq!(
        crate::util::sha256_hex(&read_file(&card, GAMES, bytes as usize)),
        before
    );
    let t = table_of(&card).unwrap();
    assert_kept_entry(&t, bytes);
    assert_eq!(t.alternate_lba, BIG / 512 - 1);
}

#[test]
fn the_games_drive_needs_room_and_the_layouts_entry_numbers() {
    let b = build();
    let d = b.cards.device(DEVICE).unwrap();
    let layout = b.cards.layout_of(d).unwrap();
    let start = layout.games_start;
    // Exactly 64 MiB from the games start to the backup GPT: made.
    let card = start + 64 * MIB + 33 * 512;
    assert_eq!(cardwrite::games_plan(layout, card, None), Games::Make(64 * MIB));
    assert_eq!(cardwrite::games_plan(layout, card - 512, None), Games::FirstStart);
    assert_eq!(cardwrite::games_plan(layout, CARD_BYTES, None), Games::FirstStart);
    // A kept drive of any size, if it ends before the backup GPT.
    let room = backup_of(CARD_BYTES) - start;
    assert_eq!(cardwrite::games_plan(layout, CARD_BYTES, Some(MIB)), Games::Keep(MIB));
    assert_eq!(cardwrite::games_plan(layout, CARD_BYTES, Some(room)), Games::Keep(room));
    for bad in [room + 512, 0, MIB + 1] {
        assert_eq!(
            cardwrite::games_plan(layout, CARD_BYTES, Some(bad)),
            Games::FirstStart,
            "{bad}"
        );
    }
    // A card that isn't whole sectors.
    assert_eq!(cardwrite::games_plan(layout, BIG + 1, None), Games::FirstStart);
    // D60firstboot reads entries 5 and 6: a layout with another number of
    // entries gets no games entry.
    let mut more = layout.clone();
    more.entries.push(more.entries[0].clone());
    assert_eq!(cardwrite::games_plan(&more, BIG, None), Games::FirstStart);
    assert_eq!(Games::Make(1).as_str(), "made");
    assert_eq!(Games::Keep(1).as_str(), "kept");
    assert_eq!(Games::FirstStart.as_str(), "first_start");
}

#[test]
fn a_system_card_is_never_written() {
    let b = build();
    let card = blank_card(b.dir.path(), "card.img", CARD_BYTES);
    let mut raw = disk(&card, CARD_BYTES);
    raw.system = true;
    let host = Host::new(vec![raw]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    assert_eq!(drive.refused, Some("system"));
    let (rep, _) = reporter();
    let err = cardwrite::write(&b.cards, &write_opts(&drive, LibraryChoice::Unset), &host, &rep)
        .unwrap_err();
    assert_eq!(code_of(&err).0, Code::BadInput);
    assert_eq!(
        code_of(&err).1.as_deref(),
        Some("This card is running your computer's system. Choose another card.")
    );
    assert_eq!(*host.opened.borrow(), 0);
}
