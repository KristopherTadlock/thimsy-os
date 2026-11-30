//! The card write job and the assembler (linux-cfw-flow 5.4), on regular
//! files as cards, with targets that record what they do or fail on
//! purpose.

use super::linux::{
    blank_card, build, disk, listed, read_file, reporter, used_card, used_disk, write_opts,
    Host, Op, CARD_BYTES, DEVICE, MIB,
};
use crate::cardwrite::{self, AssembleOptions, LibraryChoice, HOLD};
use crate::error::{code_of, drive_after_of, Code};
use crate::events::Event;
use crate::gpt;

const GAMES: u64 = 9 * MIB;
const IMAGE: u64 = 8 * MIB;

fn table_of(file: &std::path::Path) -> Option<gpt::Found> {
    let mut f = std::fs::File::open(file).unwrap();
    gpt::read(
        &mut |o, b| {
            b.copy_from_slice(&crate::util::read_at(&mut f, o, b.len())?);
            Ok(())
        },
        512,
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
    // Its backup at the image's end, not the card's: D60 moves it.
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
    // The drive as the engine left it: what a fresh listing now shows.
    let after = listed(&host, &host.disks[0], &b.cards);
    assert_eq!(r["drive_after"]["path"], after.path.as_str());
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
    // A USB disk: typed.
    let mut raw = disk(&card, CARD_BYTES);
    raw.bus = crate::drives::Bus::Usb;
    raw.removable_media = false;
    raw.card_reader = false;
    let host = Host::new(vec![raw]);
    let drive = listed(&host, &host.disks[0], &b.cards);
    assert_eq!(drive.confirm, "typed");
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
    // The card's new table ends at the image; D60 finds the games drive.
    assert_eq!(table_of(&card).unwrap().table.entries.len(), 5);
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
    // Without firmware the info partition has the README and an empty
    // firmware folder, as genimage's image does; with it, more.
    let (with, _) = assemble("three.img", true);
    assert_ne!(with["sha256"], one["sha256"]);
    assert_eq!(with["firmware_files"], 4);
}
