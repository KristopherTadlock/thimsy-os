// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use std::cell::{Cell, RefCell};
use std::io::{Seek, SeekFrom, Write};

use super::*;
use crate::record::{FLAG_BOOT, FLAG_ROOT, FLAG_UBOOT};
use crate::updater::{Done, TRIAL_BOOTS, booted_trial, commit, settle, slots};

fn done(what: &'static str, version: &str) -> Outcome {
    Ok(Done {
        what,
        version: version.into(),
    })
}

#[test]
fn the_gpt_keeps_two_copies_and_falls_back_to_the_backup() {
    let unit = Unit::new();
    let table = unit.table();
    assert!(!table.from_backup);
    assert_eq!(table.find("boot"), Some(2));
    assert_eq!(table.entry(2).first, lba(10));
    assert_eq!(table.entry(3).kind, guid(TYPE_ROOT));
    // Damage the primary header: the backup still has the table.
    unit.tear_primary_table();
    let backup = unit.table();
    assert!(backup.from_backup);
    assert_eq!(backup.entry(3).first, lba(12));
}

#[test]
fn slots_follow_the_tiling() {
    let unit = Unit::new();
    let [uboot, boot, root] = slots(&unit.table()).unwrap();
    assert_eq!((uboot.active, uboot.spare), (lba(8), lba(9)));
    assert_eq!(boot.spare, lba(11));
    assert_eq!(root.spare, lba(14));
    // An entry in neither half: not the A/B layout.
    let mut table = unit.table();
    table.entry_mut(2).first += 8;
    table.save(&unit.disk()).unwrap();
    assert!(slots(&unit.table()).unwrap_err().contains("layout"));
}

/// A table with valid checksums and numbers that no card has.
#[test]
fn slots_past_any_disks_end_are_no_layout() {
    let unit = Unit::new();
    for (number, first, last) in [
        (1, lba(8), u64::MAX),
        (1, lba(8), u64::MAX / 2),
        (3, lba(12), u64::MAX - 1),
        (3, 0, u64::MAX),
    ] {
        let mut table = unit.table();
        (table.entry_mut(number).first, table.entry_mut(number).last) = (first, last);
        assert!(
            slots(&table).unwrap_err().contains("layout"),
            "{number} {first} {last}"
        );
    }
}

#[test]
fn apply_writes_the_spare_halves_and_starts_a_trial() {
    let unit = Unit::new();
    let images = Images::new(10);
    let states = RefCell::new(vec![]);
    let o = Options {
        progress: Box::new(|state, percent| states.borrow_mut().push(format!("{state} {percent}"))),
        ..unit.options()
    };
    assert_eq!(
        apply(&o, &unit.update_file(&images, With::Uboot)),
        done("ready", "0.2.0")
    );
    assert_eq!(states.borrow().last().unwrap(), "ready 100");
    // The spares hold the new images; the installed system is untouched.
    assert!(unit.holds(9, &images.uboot));
    assert!(unit.holds(11, &images.boot));
    assert!(unit.holds(14, &images.root));
    assert!(unit.holds(12, &unit.installed.root));
    let table = unit.table();
    assert_eq!(
        table.entry(2).first,
        lba(10),
        "entries 1 to 3 are not touched before the trial"
    );
    assert_eq!(table.entry(UBOOT_NEXT).name, "uboot_next");
    assert_eq!(table.entry(BOOT_NEXT).name, "boot_next");
    let root_next = table.entry(ROOT_NEXT);
    assert_eq!(root_next.name, "root_next");
    assert_eq!((root_next.first, root_next.last), (lba(14), lba(16) - 1));
    assert_eq!(root_next.kind, guid(TYPE_ROOT));
    // The trial boot finds its root by this GUID: never one that names the running root.
    assert!(!root_next.unique.is_zero());
    assert_ne!(root_next.unique, table.entry(3).unique);
    assert_ne!(root_next.unique, table.entry(BOOT_NEXT).unique);
    let record = unit.record();
    assert_eq!((record.state, record.tries), (State::Trial, TRIAL_BOOTS));
    assert_eq!(record.flags, FLAG_UBOOT | FLAG_BOOT | FLAG_ROOT);
    assert_eq!(record.boot_id, FIRST_BOOT.as_bytes());
    // The session starting again in this boot leaves the trial alone.
    assert_eq!(what(settle(&o)), "none");
    assert_eq!(unit.record().state, State::Trial);
}

#[test]
fn an_unchanged_uboot_is_not_written() {
    let unit = Unit::new();
    let images = Images {
        uboot: unit.installed.uboot.clone(),
        ..Images::new(20)
    };
    apply(&unit.options(), &unit.update_file(&images, With::Uboot)).unwrap();
    assert!(!unit.table().entry(UBOOT_NEXT).used());
    assert_eq!(unit.record().flags, FLAG_BOOT | FLAG_ROOT);
}

/// The update files of a normal build (card.conf's CARD_UPDATE_LOADER=0): through the trial and the commit, not one byte
/// of the running U-Boot or of its spare half changes, and entry 1 stays.
#[test]
fn an_update_without_uboot_leaves_the_loader_alone() {
    let unit = Unit::new();
    let o = unit.options();
    let halves = || (unit.sha(8, MIB as usize), unit.sha(9, MIB as usize));
    let before = halves();
    apply(&o, &unit.update_file(&Images::new(25), With::NoUboot)).unwrap();
    assert!(!unit.table().entry(UBOOT_NEXT).used());
    assert_eq!(unit.record().flags, FLAG_BOOT | FLAG_ROOT);
    unit.boot_the_trial("77777777-2222-3333-4444-555555555555", 14);
    assert_eq!(what(commit(&o)), "installed");
    assert_eq!(unit.table().entry(3).first, lba(14));
    assert_eq!(unit.table().entry(1).first, lba(8));
    assert!(unit.holds(8, &unit.installed.uboot));
    assert_eq!(halves(), before);
}

#[test]
fn updates_that_are_refused() {
    let unit = Unit::new();
    let o = unit.options();
    let images = Images::new(30);
    let good = images.manifest(With::NoUboot);
    let with = |from: &str, to: &str| {
        assert!(good.contains(from));
        reason(apply(
            &o,
            &unit.update_file_with(&images, With::NoUboot, &good.replace(from, to)),
        ))
    };
    assert_eq!(with(DEVICE, "powkiddy-rgb30"), "device");
    // A signature scheme this updater does not know (the security audit's slot).
    assert_eq!(with("signature=none", "signature=ed25519"), "signature");
    // A file whose image does not match its hash: nothing pending afterwards.
    assert_eq!(with(&sha256_hex(&images.root), &"b".repeat(64)), "damaged");
    assert_eq!(unit.record().state, State::None);
    assert!(!unit.table().entry(BOOT_NEXT).used());
    // Booted from eMMC, or a trial boot: never.
    let file = unit.update_file(&images, With::NoUboot);
    unit.boot_from_disk(12, false, "1");
    assert_eq!(reason(apply(&o, &file)), "emmc");
    unit.boot_from(12, true);
    assert_eq!(reason(apply(&o, &file)), "busy");
    // A running root in a spare half (a card someone flipped by hand): never written over.
    unit.boot_from(14, false);
    assert_eq!(reason(apply(&o, &file)), "busy");
    // An image larger than its entry.
    unit.boot_from(12, false);
    let big = Images {
        boot: pattern(MIB as usize + 512, 9),
        ..images
    };
    assert_eq!(
        reason(apply(&o, &unit.update_file(&big, With::NoUboot))),
        "space"
    );
}

#[test]
fn commit_on_the_trial_boot_makes_it_the_cards_system() {
    let unit = Unit::new();
    let o = unit.options();
    let images = Images::new(40);
    apply(&o, &unit.update_file(&images, With::Uboot)).unwrap();
    // Reboot: U-Boot takes a try and boots root_next.
    unit.boot_the_trial("22222222-2222-3333-4444-555555555555", 14);
    assert_eq!(what(commit(&o)), "installed");
    let table = unit.table();
    assert_eq!(
        (table.entry(2).first, table.entry(2).last),
        (lba(11), lba(12) - 1)
    );
    assert_eq!(table.entry(3).first, lba(14));
    for next in [UBOOT_NEXT, BOOT_NEXT, ROOT_NEXT] {
        assert!(!table.entry(next).used());
    }
    // The SPL may read sector 16384 whatever the entry says (check U1): uboot stays put and holds the new U-Boot.
    assert_eq!(table.entry(1).first, lba(8));
    assert!(unit.holds(8, &images.uboot));
    assert_eq!(unit.record().state, State::None);
    assert_eq!(unit.record().version, b"0.2.0");
    // Committing again does nothing.
    assert_eq!(what(commit(&o)), "none");
    // Both copies of the table name the new system: the next update writes over the old one.
    unit.tear_primary_table();
    let table = unit.table();
    assert!(table.from_backup);
    assert_eq!(table.entry(3).first, lba(14));
}

/// linux/tests/test_update_trial.py runs the real boot.cmd on the same lines.
#[test]
fn the_trial_is_the_one_the_boot_script_reads() {
    let fixture = std::fs::read_to_string(source_dir().join("tests/fixtures/trial.txt")).unwrap();
    let unit = Unit::new();
    apply(
        &unit.options(),
        &unit.update_file(&Images::new(47), With::NoUboot),
    )
    .unwrap();
    let mut sector = 0;
    let (mut entries, mut args, mut records) = (0, 0, 0);
    for line in fixture.lines() {
        let words: Vec<&str> = line.split_whitespace().collect();
        match words[..] {
            ["sector", number] => sector = number.parse().unwrap(),
            ["entry", number, name] => {
                assert_eq!(unit.table().entry(number.parse().unwrap()).name, name);
                entries += 1;
            }
            ["arg", word] => {
                assert!(booted_trial(format!("quiet {word} panic=5").as_bytes()));
                args += 1;
            }
            ["record", state, tries, hex] => {
                if records > 0 {
                    unit.uboot_boot();
                }
                let held: String = unit
                    .sector(sector)
                    .iter()
                    .map(|b| format!("{b:02x}"))
                    .collect();
                assert_eq!(held, format!("{hex:0<1024}"), "{line}");
                let record = unit.record();
                assert_eq!((record.state as u32).to_string(), state);
                assert_eq!(record.tries.to_string(), tries);
                records += 1;
            }
            _ => assert!(line.is_empty() || line.starts_with('#'), "{line}"),
        }
    }
    assert_eq!((entries, args, records), (2, 1, 5));
}

/// The release's update file is mkupdate.py's; the other tests read archives of their own making.
#[test]
fn a_file_that_mkupdate_wrote_installs() {
    let unit = Unit::new();
    let o = unit.options();
    let mut images = Images::new(48);
    // Sizes that do not end on the archive's 512-byte blocks.
    images.uboot.push(1);
    images.boot.push(2);
    images.root.push(3);
    let file = unit.file("storage/THIMSY/thimsy-linux-0.2.0-anbernic-rg-arc-d.update.tar");
    std::fs::create_dir_all(file.parent().unwrap()).unwrap();
    let python = std::env::var_os("THIMSY_PYTHON").unwrap_or("python3".into());
    let mut make = std::process::Command::new(python);
    make.arg("-B").arg(source_dir().join("tools/mkupdate.py"));
    make.args([
        "--device",
        DEVICE,
        "--family",
        "rk3566",
        "--version",
        "0.2.0",
    ]);
    make.args(["--release", "test 49", "--commit", "abcdef1"]);
    for (name, data) in [
        ("uboot", &images.uboot),
        ("boot", &images.boot),
        ("root", &images.root),
    ] {
        let image = unit.file("images").join(name);
        put(&image, data);
        make.arg(format!("--{name}")).arg(image);
    }
    let ran = make.arg("-o").arg(&file).output().unwrap();
    assert!(
        ran.status.success(),
        "{}",
        String::from_utf8_lossy(&ran.stderr)
    );
    let manifest = check(&o, &file).unwrap();
    assert_eq!(manifest.version, b"0.2.0");
    assert_eq!(manifest.release, b"test 49");
    assert_eq!(manifest.commit, b"abcdef1");
    apply(&o, &file).unwrap();
    assert!(unit.holds(9, &images.uboot));
    assert!(unit.holds(11, &images.boot));
    assert!(unit.holds(14, &images.root));
    // One byte of the root changed: "thimsy-update check" says so.
    let root = manifest.image(Region::Root).unwrap();
    let mut archive = std::fs::File::options().write(true).open(&file).unwrap();
    archive.seek(SeekFrom::Start(root.offset + 10)).unwrap();
    archive.write_all(&[!images.root[10]]).unwrap();
    assert_eq!(check(&o, &file).unwrap_err().reason, "damaged");
}

/// commit copies a new U-Boot before it touches the table. A power cut after the copy and before the table is saved
/// leaves the new U-Boot in place and the trial pending: the next trial boot commits with an identical copy.
#[test]
fn a_power_cut_after_the_uboot_copy_commits_on_the_next_trial_boot() {
    let unit = Unit::new();
    let o = unit.options();
    let images = Images::new(42);
    apply(&o, &unit.update_file(&images, With::Uboot)).unwrap();
    unit.set_boot_id("29999999-2222-3333-4444-555555555555");
    assert!(unit.uboot_boot());
    // What the cut commit did before the cut: the copy only.
    unit.disk().write(8 * MIB, &images.uboot).unwrap();
    assert!(unit.table().entry(UBOOT_NEXT).used());
    assert!(unit.table().entry(ROOT_NEXT).used());
    assert_eq!(unit.record().state, State::Trial);
    // The next boot is another trial.
    assert!(unit.uboot_boot());
    unit.boot_from(14, true);
    assert_eq!(what(commit(&o)), "installed");
    assert!(unit.holds(8, &images.uboot));
    assert_eq!(unit.table().entry(3).first, lba(14));
    assert!(!unit.table().entry(UBOOT_NEXT).used());
    assert_eq!(unit.record().state, State::None);
}

#[test]
fn an_spl_that_follows_the_entry_gets_the_uboot_entry_flipped() {
    let unit = Unit::new();
    let o = Options {
        spl_follows_uboot_entry: true,
        ..unit.options()
    };
    apply(&o, &unit.update_file(&Images::new(45), With::Uboot)).unwrap();
    unit.boot_the_trial("33333333-2222-3333-4444-555555555555", 14);
    commit(&o).unwrap();
    assert_eq!(unit.table().entry(1).first, lba(9));
    assert!(unit.holds(8, &unit.installed.uboot));
}

#[test]
fn three_failed_boots_roll_back() {
    let unit = Unit::new();
    let o = unit.options();
    apply(&o, &unit.update_file(&Images::new(50), With::NoUboot)).unwrap();
    unit.set_boot_id("44444444-2222-3333-4444-555555555555");
    // Three tries that never reach Nano's first frame, then U-Boot gives up and boots the old halves.
    assert_eq!(
        [(); 4].map(|()| unit.uboot_boot()),
        [true, true, true, false]
    );
    assert_eq!(unit.record().state, State::Failed);
    unit.boot_from(12, false);
    assert_eq!(what(commit(&o)), "none", "not a trial boot");
    assert_eq!(settle(&o), done("rolled-back", "0.2.0"));
    let table = unit.table();
    assert_eq!(
        (table.entry(2).first, table.entry(3).first),
        (lba(10), lba(12))
    );
    assert!(!table.entry(BOOT_NEXT).used());
    assert_eq!(unit.record().state, State::None);
    assert_eq!(what(settle(&o)), "none");
}

/// U-Boot does not try an update whose count it cannot write back: it boots the card's system.
#[test]
fn a_trial_that_was_never_booted_is_rolled_back() {
    let unit = Unit::new();
    let o = unit.options();
    apply(&o, &unit.update_file(&Images::new(55), With::NoUboot)).unwrap();
    unit.set_boot_id("45444444-2222-3333-4444-555555555555");
    assert_eq!(settle(&o), done("rolled-back", "0.2.0"));
    assert!(!unit.table().entry(ROOT_NEXT).used());
    assert_eq!(unit.record().state, State::None);
}

#[test]
fn two_updates_alternate_the_halves() {
    let unit = Unit::new();
    let o = unit.options();
    let first = Images::new(60);
    apply(&o, &unit.update_file(&first, With::NoUboot)).unwrap();
    unit.boot_the_trial("55555555-2222-3333-4444-555555555555", 14);
    commit(&o).unwrap();
    // The next boot is a plain one from the second halves; the next update goes into the first.
    unit.set_boot_id("66666666-2222-3333-4444-555555555555");
    unit.boot_from(14, false);
    assert_eq!(what(settle(&o)), "none");
    let second = Images::new(70);
    apply(&o, &unit.update_file(&second, With::NoUboot)).unwrap();
    assert_eq!(unit.table().entry(BOOT_NEXT).first, lba(10));
    assert_eq!(unit.table().entry(ROOT_NEXT).first, lba(12));
    assert!(unit.holds(12, &second.root));
    assert!(unit.holds(14, &first.root));
}

/// A record left in sector 16383 by an earlier install that a re-written image (bmap skips empty ranges) did not
/// overwrite: no next entries, another boot id.
#[test]
fn a_stale_record_from_an_earlier_card_is_cleared_quietly() {
    let unit = Unit::new();
    let stale = Record {
        state: State::Trial,
        tries: 2,
        flags: 0,
        version: "0.1.0".into(),
        boot_id: "old".into(),
    };
    unit.disk().write(RECORD_OFFSET, &stale.encode()).unwrap();
    assert_eq!(what(settle(&unit.options())), "none");
    assert_eq!(unit.record().state, State::None);
}

/// D60firstboot makes the games drive while the player already starts an update from a USB drive. Its entry is Linux
/// reserved until it has its filesystem; one that is reserved again at a later boot is formatted, with whatever the player
/// has put there.
#[test]
fn a_games_entry_finished_while_the_update_is_written_stays_finished() {
    let unit = Unit::new();
    unit.retype(6, TYPE_RESERVED);
    let finished = Cell::new(false);
    let o = Options {
        progress: Box::new(|state, _| {
            if state == "verifying" && !finished.replace(true) {
                unit.retype(6, TYPE_BASIC);
            }
        }),
        ..unit.options()
    };
    apply(&o, &unit.update_file(&Images::new(80), With::Uboot)).unwrap();
    assert!(finished.get());
    assert_eq!(unit.table().entry(6).kind, guid(TYPE_BASIC));
    assert_eq!(unit.table().entry(ROOT_NEXT).first, lba(14));
}

/// The same with an earlier update still waiting: dropping it writes the table too.
#[test]
fn a_games_entry_finished_before_a_waiting_update_is_dropped_stays_finished() {
    let unit = Unit::new();
    unit.retype(6, TYPE_RESERVED);
    let images = Images {
        uboot: unit.installed.uboot.clone(),
        ..Images::new(82)
    };
    let file = unit.update_file(&images, With::Uboot);
    apply(&unit.options(), &file).unwrap();
    let finished = Cell::new(false);
    let o = Options {
        log: Box::new(|line| {
            if line.contains("U-Boot is unchanged") {
                finished.set(true);
                unit.retype(6, TYPE_BASIC);
            }
        }),
        ..unit.options()
    };
    apply(&o, &file).unwrap();
    assert!(finished.get());
    assert_eq!(unit.table().entry(6).kind, guid(TYPE_BASIC));
    assert_eq!(unit.table().entry(ROOT_NEXT).first, lba(14));
}

/// The same at the trial boot: D60firstboot starts at Nano's first frame, the commit as the menu shows.
#[test]
fn a_games_entry_finished_during_the_commit_stays_finished() {
    let unit = Unit::new();
    unit.retype(6, TYPE_RESERVED);
    apply(
        &unit.options(),
        &unit.update_file(&Images::new(85), With::Uboot),
    )
    .unwrap();
    unit.boot_the_trial("77777777-2222-3333-4444-555555555555", 14);
    let o = Options {
        progress: Box::new(|state, _| {
            if state == "committing" {
                unit.retype(6, TYPE_BASIC);
            }
        }),
        ..unit.options()
    };
    assert_eq!(what(commit(&o)), "installed");
    assert_eq!(unit.table().entry(6).kind, guid(TYPE_BASIC));
    assert_eq!(unit.table().entry(3).first, lba(14));
}

#[test]
fn a_file_that_is_gone_costs_no_waiting_trial() {
    let unit = Unit::new();
    let images = Images {
        uboot: unit.installed.uboot.clone(),
        ..Images::new(90)
    };
    let file = unit.update_file(&images, With::Uboot);
    apply(&unit.options(), &file).unwrap();
    // The drive is pulled after the file was checked: U-Boot is compared in between.
    let o = Options {
        log: Box::new(|line| {
            if line.contains("U-Boot is unchanged") {
                std::fs::remove_file(&file).unwrap();
            }
        }),
        ..unit.options()
    };
    assert_eq!(reason(apply(&o, &file)), "nofile");
    assert_eq!(unit.record().state, State::Trial);
    assert!(unit.table().entry(ROOT_NEXT).used());
}

/// The session ended while an update was written; its successor settles, and the player asks again.
#[test]
fn two_programs_never_write_the_card_at_once() {
    let unit = Unit::new();
    let file = unit.update_file(&Images::new(95), With::Uboot);
    let second = Cell::new(None);
    let o = Options {
        progress: Box::new(|state, _| {
            if state == "writing" && second.get().is_none() {
                let o = unit.options();
                second.set(Some((reason(apply(&o, &file)), what(settle(&o)))));
            }
        }),
        ..unit.options()
    };
    apply(&o, &file).unwrap();
    assert_eq!(second.get(), Some(("busy", "none")));
    assert_eq!(unit.record().state, State::Trial);
}

/// The image on a larger card: D60firstboot moved the backup table to the card's end and made the games entry over the
/// rest. Two updates, each with a new U-Boot, write nothing behind root's halves.
#[test]
fn a_grown_card_keeps_its_other_partitions_through_two_updates() {
    const CARD: u64 = 32;
    let unit = Unit::new();
    let o = unit.options();
    let image = unit.table();
    unit.resize(CARD);
    let mut grown = Gpt::new(lba(CARD), Guid([0x43; 16]));
    for n in 1..=6 {
        *grown.entry_mut(n) = image.entry(n).clone();
    }
    grown.entry_mut(6).last = lba(CARD - 1) - 1;
    grown.save(&unit.disk()).unwrap();
    let theirs = pattern(((CARD - 1 - 16) * MIB) as usize, 99);
    unit.disk().write(16 * MIB, &theirs).unwrap();
    for (i, root) in [14, 12].into_iter().enumerate() {
        let images = Images::new(100 + 10 * i as u8);
        apply(&o, &unit.update_file(&images, With::Uboot)).unwrap();
        unit.boot_the_trial(&format!("8888888{i}-2222-3333-4444-555555555555"), root);
        assert_eq!(what(commit(&o)), "installed");
        unit.set_boot_id(&format!("9999999{i}-2222-3333-4444-555555555555"));
        unit.boot_from(root, false);
        assert_eq!(what(settle(&o)), "none");
        assert!(unit.holds(8, &images.uboot));
        let after = unit.table();
        assert_eq!(after.entry(3).first, lba(root));
        for n in 4..=6 {
            assert_eq!(after.entry(n), grown.entry(n));
        }
    }
    assert!(unit.holds(16, &theirs));
}
