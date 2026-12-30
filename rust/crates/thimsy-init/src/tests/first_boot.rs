// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The first boot with the power cut, or a tool failing, at every one of its steps. linux/tests/test_rcs.py runs the
//! program itself, with D60firstboot, on disks that its own fake tools keep.

use std::collections::BTreeSet;

use super::card::{BASIC_DATA, Card, Contents, Fault, INDEX, MARKER, RESERVED, settings};
use super::{Random, World};
use crate::first_boot::filesystem::{TooShort, exfat, exfat_id, exfat_label, other};
use crate::first_boot::table::{Table, is_pinned, is_random};
use crate::first_boot::{Call, Settings, System, Tools};

/// The end state of a card with a drive that was made here.
fn assert_new_drive(card: &Card) {
    let games = &card.entries[&6];
    assert_eq!((&games.kind[..], &games.name[..]), (BASIC_DATA, "games"));
    let end = (card.size - 33) / card.mib() * card.mib();
    assert_eq!((games.start, games.start + games.size), (card.place, end));
    let (contents, files) = card.drive.as_ref().unwrap();
    let Contents::ExFat {
        serial,
        label,
        whole: true,
        ..
    } = contents
    else {
        panic!("{contents:?}");
    };
    assert_eq!(label, "THIMSY");
    let folder = "/storage/.config/thimsy/data/system/nano_scrape";
    let has_failed = |tool| card.failed.contains(tool);
    if has_failed("mount") || has_failed("cp") || has_failed("dd") {
        // The drive is used without all of the games, or without their index: it is not made again for that.
        assert!(!files.contains("a saved game"));
    } else if card.world.path("/usr/share/thimsy/pack-ins").exists() {
        assert!(
            files.contains("ROMs") && files.contains("ES-DE"),
            "{files:?}"
        );
        let source = "/usr/share/thimsy/pack-ins/nano-index.json";
        if card.world.path(source).exists() {
            let id = format!("/storage/{:04X}-{:04X}/", serial >> 16, serial & 0xffff);
            let index = card.world.read(INDEX);
            assert!(index.contains(&id), "{index} is not for {id}");
            assert!(card.is_nanos(INDEX) && card.is_nanos(folder));
        } else {
            assert!(!card.world.path(folder).exists());
        }
    } else {
        assert!(files.is_empty() && !card.world.path(folder).exists());
    }
    assert_finished(card);
}

/// The same with all that the bundle has, which is asked for again after a fault: only when nothing can be read of
/// where it is does the drive come without it.
fn assert_programs(card: &Card) {
    assert_new_drive(card);
    let (_, files) = card.drive.as_ref().unwrap();
    if !card.failed.contains("dd") {
        for name in [
            "ROMs",
            "ES-DE",
            "ppsspp/ppsspp-1.img",
            "retroarch/cores/nes 2.img",
        ] {
            assert!(
                files.contains(name),
                "no {name}: {files:?} {:?}",
                card.failed
            );
        }
        assert!(card.world.path(INDEX).exists());
    }
    assert!(!card.world.path("/run/thimsy/boot/firstboot.stop").exists());
    // rcK unmounts what a stop left.
    assert!(!card.mounted);
}

/// A library that was there before is there still.
fn assert_library(card: &Card, sectors: i64) {
    let games = &card.entries[&6];
    assert_eq!((&games.kind[..], &games.name[..]), (BASIC_DATA, "games"));
    assert_eq!((games.start, games.size), (card.place, sectors));
    let (_, files) = card.drive.as_ref().unwrap();
    assert_eq!(files.iter().collect::<Vec<_>>(), ["a saved game"]);
    assert_eq!(card.formats, 0);
    assert!(!card.world.path(INDEX).exists());
    assert_finished(card);
}

fn assert_finished(card: &Card) {
    assert_eq!(card.entries[&5].kind, RESERVED);
    assert_eq!(card.last, card.size - 34);
    let mut guids: Vec<_> = card.entries.values().map(|entry| &entry.guid).collect();
    guids.push(&card.guid);
    assert!(guids.iter().all(|guid| is_random(guid)), "{guids:?}");
    guids.sort_unstable();
    guids.dedup();
    assert_eq!(guids.len(), 7);
    for name in [MARKER, "/storage/.config/.thimsy-nano-index.tmp"] {
        assert!(card.world.path(name).symlink_metadata().is_err(), "{name}");
    }
    for name in ["lock", "probe"] {
        let path = format!("/run/thimsy/boot/firstboot.{name}");
        assert!(!card.world.path(&path).exists(), "{path}");
    }
}

/// Boots until the drive is there, and once more, which changes nothing.
fn finish(card: &mut Card, assert_done: &dyn Fn(&Card)) {
    card.boot();
    assert_eq!(card.run(), Some(true), "{:#?}", card.calls);
    assert_done(card);
    let formats = card.formats;
    card.boot();
    assert_eq!(card.run(), Some(true));
    let changes = |call: &&String| !call.starts_with("sfdisk --dump");
    assert_eq!(card.calls.iter().find(changes), None);
    assert_eq!(card.formats, formats);
    assert_done(card);
}

/// `make` a card and run it with each fault, then to its end.
fn try_everywhere(make: &dyn Fn() -> Card, assert_done: &dyn Fn(&Card)) {
    let mut card = make();
    assert_eq!(card.run(), Some(true));
    assert_done(&card);
    let steps = card.steps;
    assert!(steps > 3);
    for step in 1..=steps {
        for fault in [
            Fault::Cut(step),
            Fault::Torn(step),
            Fault::Fails(step),
            Fault::FailsAfter(step),
            Fault::Stop(step),
        ] {
            // Every state that the cut can leave of what was not synced.
            let mut left = vec![(0, 0)];
            let mut is_first = true;
            while let Some(keep) = left.pop() {
                let mut card = make();
                (card.fault, card.keep) = (fault, keep);
                let was_cut = card.run().is_none();
                let states = card.states();
                if is_first && was_cut {
                    left = (0..states.0)
                        .flat_map(|drive| (0..states.1).map(move |tree| (drive, tree)))
                        .filter(|keep| *keep != (0, 0))
                        .collect();
                }
                is_first = false;
                finish(&mut card, assert_done);
            }
        }
    }
}

#[test]
fn a_new_card_survives_a_fault_at_every_step() {
    try_everywhere(&|| Card::written(512, false), &assert_new_drive);
}

#[test]
fn and_one_whose_games_have_no_index() {
    let make = || Card::written(512, false).without_index();
    try_everywhere(&make, &assert_new_drive);
}

#[test]
fn and_one_whose_programs_come_in_a_bundle() {
    for sector in [512, 4096] {
        let make = || Card::written(sector, false).with_bundle();
        try_everywhere(&make, &assert_programs);
    }
}

#[test]
fn cuts_and_stops_one_after_another_leave_no_program_out() {
    let mut random = Random(43);
    for _ in 0..100 {
        let mut card = Card::written(512, false).with_bundle();
        for _ in 0..random.below(6) {
            card.boot();
            let step = 1 + random.below(50);
            card.fault = [Fault::Cut, Fault::Torn, Fault::Stop][random.below(3)](step);
            card.run();
        }
        finish(&mut card, &assert_programs);
    }
}

/// The tools that run in the copy alone.
const COPY: [&str; 4] = ["mount", "tar", "tar's end", "sha256sum"];

#[test]
fn the_copy_is_compared_as_the_card_has_it() {
    let mut card = Card::written(512, false).with_bundle();
    assert_eq!(card.run(), Some(true));
    let tools: Vec<_> = card
        .calls
        .iter()
        .map(|call| call.split(' ').next().unwrap())
        .skip_while(|tool| *tool != "mount")
        .collect();
    let copy = "mount tar dd dd dd sync umount mount sha256sum sha256sum umount";
    let rest = "dd sync sfdisk sync chown chown thimsy-prop sync sfdisk sfdisk sync";
    assert_eq!(tools.join(" "), format!("{copy} {rest}"));
    let tenths: String = (1..10).map(|n| format!("{n}0 %\n")).collect();
    assert_eq!(
        card.world.read("/run/thimsy/boot/setup.log"),
        format!(
            "Preparing the games drive.\nCopying the programs and games.\n{tenths}\
             Listing the pack-in games.\nThe games drive is ready.\n"
        )
    );
}

#[test]
fn a_tool_that_fails_in_the_copy_has_it_made_once_more() {
    let mut whole = Card::written(512, false).with_bundle();
    assert_eq!(whole.run(), Some(true));
    let mut tried = BTreeSet::new();
    for step in 1..=whole.steps {
        for fault in [Fault::Fails(step), Fault::FailsAfter(step)] {
            let mut card = Card::written(512, false).with_bundle();
            card.fault = fault;
            card.run();
            if COPY.contains(&&card.fault_at[..]) || card.failed.contains("dd of a piece") {
                assert_eq!(card.formats, 2, "{fault:?}: {}", card.fault_at);
                assert_programs(&card);
                tried.insert(card.fault_at.clone());
            }
        }
    }
    assert_eq!(tried.len(), COPY.len() + 1, "{tried:?}");
}

#[test]
fn what_an_earlier_stop_left_stops_nothing() {
    let mut card = Card::written(512, false).with_bundle();
    card.world.write("/run/thimsy/boot/firstboot.stop", "");
    assert_eq!(card.run(), Some(true));
    assert_programs(&card);
    assert_eq!(card.formats, 1);
}

#[test]
fn a_stop_ends_the_copy_at_its_next_step() {
    let mut whole = Card::written(512, false).with_bundle();
    assert_eq!(whole.run(), Some(true));
    let mut stopped = 0;
    for step in 1..=whole.steps {
        let mut card = Card::written(512, false).with_bundle();
        card.fault = Fault::Stop(step);
        if card.run() == Some(true) {
            assert_programs(&card); // not in the copy
            assert!(!COPY.contains(&&card.fault_at[..]), "{}", card.fault_at);
            continue;
        }
        stopped += 1;
        // The piece or the check that it came to is the last.
        let later = card.calls[card.calls_before_stop..].iter();
        let is_new =
            |call: &&String| call.contains(" bs=1048576 ") || call.starts_with("sha256sum");
        let was_at_one =
            later.clone().next().is_some_and(|call| is_new(&call)) && !card.fault_at.is_empty();
        assert_eq!(
            later.filter(is_new).count(),
            usize::from(was_at_one),
            "{step} {:?}",
            card.calls
        );
        assert_eq!((card.formats, &card.entries[&6].kind[..]), (1, RESERVED));
        let log = card.world.read("/dev/kmsg");
        assert!(log.ends_with("switches off: the copy starts again at the next boot\n"));
        for name in ["lock", "stop", "probe"] {
            let path = format!("/run/thimsy/boot/firstboot.{name}");
            assert!(!card.world.path(&path).exists(), "{path}");
        }
        finish(&mut card, &assert_programs);
    }
    assert!(stopped > 10, "{stopped}");
}

#[test]
fn a_program_that_is_wrong_twice_goes_and_the_drive_is_used() {
    let wrong = "ppsspp/ppsspp-1.img";
    let mut card = Card::written(512, false).with_bundle();
    card.wrong = Some(wrong);
    assert_eq!(card.run(), Some(true));
    assert_eq!((card.formats, &card.entries[&6].kind[..]), (2, BASIC_DATA));
    let (_, files) = card.drive.as_ref().unwrap();
    assert!(!files.contains(wrong) && files.contains("retroarch/cores/nes 2.img"));
    assert_eq!(card.deleted, [wrong]); // of the second copy alone
    assert!(!card.world.path(INDEX).exists());
    let log = card.world.read("/dev/kmsg");
    for line in [
        "ppsspp/ppsspp-1.img is not whole on the new drive\n",
        "the programs were not copied whole: once more\n",
        "the games drive on mmcblk1p6 is used without all of the programs and games\n",
    ] {
        assert!(log.contains(line), "{log}");
    }
}

#[test]
fn a_drive_that_stays_in_use_is_not_formatted_again() {
    let mut card = Card::written(512, false).with_bundle();
    card.busy = 6;
    assert_eq!(card.run(), Some(true));
    assert_eq!((card.formats, &card.entries[&6].kind[..]), (1, BASIC_DATA));
    let log = card.world.read("/run/thimsy/boot/setup.log");
    assert!(log.ends_with("after a restart.\n"), "{log}");
}

#[test]
fn a_bundle_is_only_read_when_it_is_the_systems_and_out_of_the_way() {
    // The new drive's first cluster is 128 KiB from its start.
    let room = super::card::BUNDLE - 810;
    let cases = [
        ("ab12", room - 1, true),
        ("ab12", room, false),
        ("ab123", 300, false),
        ("", 300, false),
    ];
    for (id, copies, is_read) in cases {
        let mut card = Card::written(512, false).with_bundle();
        card.set_layout(id, copies);
        assert_eq!(card.run(), Some(true));
        let count = card
            .calls
            .iter()
            .filter(|call| call.starts_with("tar"))
            .count();
        assert_eq!(count, usize::from(is_read), "{id} {copies}");
        assert_eq!(card.entries[&6].kind, BASIC_DATA);
    }
    for layout in [
        None,
        Some(""),
        Some("bundle.start=2048\nbundle.size=1\nbundle.copy=1"), // cut
        Some("bundle.start=-1\nbundle.size=1\nbundle.copy=1\n"),
        Some("bundle.start=1\nbundle.size= 1\nbundle.copy=1\n"),
        Some("bundle.start=1\nbundle.size=1\nbundle.copy=99999999999999999999\n"),
        Some(
            "bundle.start=4398046511103\nbundle.size=1\nbundle.copy=4398046511103\nbundle.id=ab12\n",
        ),
    ] {
        let mut card = Card::written(512, false).with_bundle();
        let path = "/usr/share/thimsy/card-layout";
        match layout {
            Some(text) => card.world.write(path, text),
            None => std::fs::remove_file(card.world.path(path)).unwrap(),
        }
        assert_eq!(card.run(), Some(true));
        assert!(!card.calls.iter().any(|call| call.starts_with("tar")));
        assert_eq!(card.entries[&6].kind, BASIC_DATA);
    }
}

#[test]
fn so_does_one_with_the_images_guids() {
    let make = || Card::written(512, true).without_pack_ins();
    try_everywhere(&make, &assert_new_drive);
}

#[test]
fn and_one_with_large_sectors() {
    let make = || Card::written(4096, false).without_pack_ins();
    try_everywhere(&make, &assert_new_drive);
}

#[test]
fn a_kept_exfat_survives_a_fault_at_every_step() {
    let make = || {
        let library = Contents::ExFat {
            serial: 7,
            label: "MINE".into(),
            length: 300 * 2048,
            whole: true,
        };
        Card::written(512, true).with_library(library)
    };
    try_everywhere(&make, &|card| assert_library(card, 300 * 2048));
}

#[test]
fn a_kept_ext4_or_fat_survives_a_fault_at_every_step() {
    for library in [Contents::Ext4, Contents::Fat] {
        let make = || Card::written(512, false).with_library(library.clone());
        // To the last sector: the kernel mounts no ext4 that is longer than its partition.
        let whole = |card: &Card| assert_library(card, card.last + 1 - card.place);
        try_everywhere(&make, &whole);
    }
}

#[test]
fn several_faults_one_after_another_end_well_too() {
    let mut random = Random(41);
    for round in 0..100 {
        let pinned = round % 2 == 0;
        let mut card = Card::written(512, pinned);
        for _ in 0..random.below(6) {
            card.boot();
            let step = 1 + random.below(60);
            card.fault =
                [Fault::Cut, Fault::Torn, Fault::Fails, Fault::FailsAfter][random.below(4)](step);
            card.keep = (0, 0); // what is certain to be on the card
            card.run();
        }
        finish(&mut card, &assert_new_drive);
    }
}

#[test]
fn a_drive_that_stays_in_use_is_asked_for_again() {
    let mut card = Card::written(512, false);
    card.busy = 3;
    assert_eq!(card.run(), Some(true));
    let umounts = card.calls.iter().filter(|call| call.starts_with("umount"));
    assert_eq!(umounts.count(), 4);
    assert_new_drive(&card);
    let mut card = Card::written(512, false);
    card.busy = 100;
    assert_eq!(card.run(), Some(true));
    let umounts = card.calls.iter().filter(|call| call.starts_with("umount"));
    assert_eq!(umounts.count(), 6); // at once, and after each of five seconds
    let log = card.world.read("/run/thimsy/boot/setup.log");
    assert!(log.ends_with("after a restart.\n"), "{log}");
    finish(&mut card, &assert_new_drive);
}

#[test]
fn a_partition_6_of_another_table_is_not_written_to() {
    let mut card = Card::written(512, false);
    card.add_partition(6, 616 * 2048); // where data is
    assert_eq!(card.run(), Some(true));
    assert_eq!((card.formats, &card.entries[&6].kind[..]), (0, RESERVED));
    finish(&mut card, &assert_new_drive);
    let mut card = Card::written(512, false).with_library(Contents::Ext4);
    card.add_partition(6, 616 * 2048);
    assert_eq!(card.run(), Some(true));
    let whole = |card: &Card| assert_library(card, card.last + 1 - card.place);
    whole(&card);
    let uevent = card.world.read("/sys/class/block/mmcblk1p6/uevent");
    assert_eq!(uevent, "", "announced");
    finish(&mut card, &whole);
}

#[test]
fn a_table_that_cannot_be_read_whole_stops_it() {
    let card = Card::written(512, false);
    let good = card.dump();
    let table = Table::parse(good.as_bytes()).unwrap();
    assert_eq!((table.entries.len(), table.sector), (5, 512));
    assert_eq!((table.last, table.used()), (card.last, 808 * 2048));
    let line = good.lines().last().unwrap();
    let cases = [
        String::new(),
        good.replace("label: gpt", "label: dos"),
        good.replace("last-lba: ", "last-lba: x"),
        good.replace("last-lba: ", "last: "),
        good.replace("sector-size: 512", "sector-size: 0"),
        good.replace("sector-size: 512", "sector-size: 513"),
        good.replace("sector-size: 512", "sector-size: 2097152"),
        // An entry that is left out could be the one that is formatted over.
        good.replace(line, "/dev/mmcblk1p5 : size= 1, type=x"),
        good.replace(line, "/dev/mmcblk1p5 : start= -1, size= 1, type=x"),
        good.replace(line, "/dev/mmcblk1p5 : start= 1 2, size= 1, type=x"),
        good.replace(
            line,
            "/dev/mmcblk1p5 : start= 1, size= 99999999999999999999, type=x",
        ),
        good.replace(
            line,
            "/dev/mmcblk1p5 : start= 1, size= 4398046511104, type=x",
        ),
        good.replace(line, "/dev/mmcblk1p5 : start= 1, size= 1"),
        good.replace(
            line,
            "/dev/mmcblk1p5 : start= 1, size= 1, type=x, name=\"cut",
        ),
        good.replace(line, "/dev/mmcblk1p : start= 1, size= 1, type=x"),
        good.replace(line, "/dev/mmcblk1p99999999999 : start= 1, size= 1, type=x"),
    ];
    for dump in cases {
        assert_eq!(Table::parse(dump.as_bytes()), None, "{dump}");
    }
    let mut noise = Random(5);
    for _ in 0..20_000 {
        let mut bytes = good.clone().into_bytes();
        for _ in 0..1 + noise.below(4) {
            let at = noise.below(bytes.len());
            match noise.below(3) {
                0 => bytes[at] = noise.below(256) as u8,
                1 => bytes.truncate(at.max(1)),
                _ => {
                    let from = noise.below(bytes.len());
                    bytes.insert(at, bytes[from]);
                }
            }
        }
        let _ = Table::parse(&bytes); // whatever it says: it ends
    }
}

#[test]
fn a_name_is_all_between_its_quotes() {
    let read = |fields: &str| {
        let dump = format!("label: gpt\nlast-lba: 99\n/dev/sda6 : {fields}\n");
        let table = Table::parse(dump.as_bytes()).unwrap();
        String::from_utf8(table.entry(6).unwrap().name.clone()).unwrap()
    };
    let entry = "start= 1, size= 2, type=AB, uuid=CD";
    for (text, want) in [
        (", name=\"games\"", "games"),
        (", name=\"games,old\"", "games,old"),
        (", name=\"games\", attrs=\"GUID:48,63\"", "games"),
        (", attrs=\"GUID:63\"", ""),
        (", name=\"a : b, size=7\"", "a : b, size=7"),
        (", name=\"\\x22games\\x22\"", "\\x22games\\x22"),
        ("", ""),
    ] {
        assert_eq!(read(&format!("{entry}{text}")), want);
    }
}

#[test]
fn guids_by_version() {
    let name_based = "5eed0000-0000-5000-8000-000000000000";
    let random = "5eed0000-0000-4000-b000-000000000000";
    assert!(is_pinned(name_based) && !is_random(name_based));
    assert!(is_random(random) && !is_pinned(random));
    for wrong in [
        "",
        "5eed0000-0000-5000-c000-000000000000",
        "5eed0000-0000-5000-8000-00000000000",
        "5eed0000-0000-5000-8000-0000000000000",
        "5eed0000-0000-5000-8000-00000000000g",
        "5eed0000x0000-5000-8000-000000000000",
        "5eed0000-0000-4000-b000-00000000 000",
    ] {
        assert!(!is_pinned(wrong) && !is_random(wrong), "{wrong}");
    }
}

/// An exFAT's boot sector with one field changed.
fn boot_sector(at: usize, bytes: &[u8]) -> Vec<u8> {
    let mut boot = vec![0; 512];
    boot[3..11].copy_from_slice(b"EXFAT   ");
    boot[72..80].copy_from_slice(&1_000_000u64.to_le_bytes());
    boot[88] = 128;
    boot[96] = 5;
    boot[100..104].copy_from_slice(&[0xcd, 0xab, 0x34, 0x12]);
    boot[108..110].copy_from_slice(&[9, 3]);
    boot[510..].copy_from_slice(b"\x55\xaa");
    boot[at..at + bytes.len()].copy_from_slice(bytes);
    boot
}

#[test]
fn an_exfat_needs_fields_that_one_can_have() {
    let good = boot_sector(0, b"");
    let read = exfat(&good).unwrap().unwrap();
    assert_eq!(
        (read.length, read.shift, read.root, read.cluster),
        (1_000_000, 9, 128 + 3 * 8, 4096)
    );
    assert_eq!(exfat_id(&good).as_deref(), Some("1234-ABCD"));
    for (at, bytes) in [
        (3, &b"exfat"[..]),
        (510, b"\xaa\x55"),
        (72, &[0; 8]),
        (72, &[0xff; 8]),                  // longer than any disk
        (72, &[152, 0, 0, 0, 0, 0, 0, 0]), // it ends where its root directory would start
        (96, &[1, 0, 0, 0]),
        (96, &[0xff; 4]),
        (108, &[8]),
        (108, &[13]),
        (108, &[9, 17]),
        (108, &[12, 255]),
    ] {
        assert_eq!(exfat(&boot_sector(at, bytes)), Ok(None), "{at} {bytes:?}");
    }
    for length in [0, 10, 11, 511] {
        assert_eq!(exfat(&good[..length]), Err(TooShort));
    }
    assert_eq!(exfat_id(&boot_sector(100, &[0; 4])), None);
}

#[test]
fn a_label_is_its_ascii() {
    let entry = |kind: u8, count: u8, text: &[u16]| {
        let mut entry = vec![0; 32];
        entry[..2].copy_from_slice(&[kind, count]);
        for (at, unit) in text.iter().take(15).enumerate() {
            entry[2 + 2 * at..4 + 2 * at].copy_from_slice(&unit.to_le_bytes());
        }
        entry
    };
    let rest = [entry(0x81, 0, &[]), entry(0x82, 0, &[])].concat();
    let text: Vec<u16> = "Spiele ü\u{7}\u{3042} \u{1f600}".encode_utf16().collect();
    let label = |count| exfat_label(&[entry(0x83, count, &text), rest.clone()].concat());
    assert_eq!(label(8), Ok(Some("Spiele ?".into())));
    assert_eq!(label(200), Ok(Some("Spiele ??? ".into()))); // 11 at most
    assert_eq!(exfat_label(&rest), Ok(Some(String::new())));
    assert_eq!(exfat_label(&rest[..32]), Ok(None)); // no up-case table
    assert_eq!(exfat_label(&[&[0; 32], &rest[..]].concat()), Ok(None)); // after the end
    assert_eq!(exfat_label(&rest[..31]), Err(TooShort));
}

#[test]
fn a_fat_and_an_ext_are_told_by_their_fields() {
    let with = |parts: &[(usize, &[u8])]| {
        let mut start = vec![0; 2048];
        for (at, bytes) in parts {
            start[*at..*at + bytes.len()].copy_from_slice(bytes);
        }
        other(&start)
    };
    let ext: (usize, &[u8]) = (1080, b"\x53\xef");
    assert_eq!(with(&[ext]), Ok(Some("an ext4")));
    assert_eq!(with(&[ext, (1114, &[3])]), Ok(None)); // an older one's copy
    let sign: (usize, &[u8]) = (510, b"\x55\xaa");
    let fields: (usize, &[u8]) = (11, &[0, 2, 64, 32, 0, 2]);
    let jump: (usize, &[u8]) = (0, &[0xeb]);
    assert_eq!(with(&[sign, jump, fields]), Ok(Some("a FAT")));
    assert_eq!(with(&[sign, (0, &[0xe9]), fields]), Ok(Some("a FAT")));
    assert_eq!(
        with(&[ext, (1114, &[3]), sign, jump, fields]),
        Ok(Some("a FAT"))
    );
    for wrong in [
        &[jump, fields][..],
        &[sign, fields],
        &[sign, jump],
        &[sign, jump, fields, (11, &[1])],
        &[sign, jump, fields, (13, &[0])],
        &[sign, jump, fields, (13, &[3])],
        &[sign, jump, fields, (14, &[0])],
        &[sign, jump, fields, (16, &[0])],
        &[sign, jump, fields, (16, &[3])],
        &[],
    ] {
        assert_eq!(with(wrong), Ok(None), "{wrong:?}");
    }
    for length in [0, 512, 1081] {
        assert_eq!(other(&vec![0; length]), Err(TooShort), "{length}");
    }
}

#[test]
fn settings_have_no_values_of_their_own() {
    let all = [
        ("THIMSY_GAMES_NAME", "games"),
        ("THIMSY_GAMES_LABEL", "THIMSY"),
        ("THIMSY_GAMES_MIN_MIB", "64"),
        ("THIMSY_INFO_NAME", "info"),
        ("THIMSY_SEED_WAIT_S", "5"),
    ];
    let read = |changed: &str, value: Option<&str>| {
        Settings::from_variables(|name| {
            if name == changed {
                return value.map(str::to_owned);
            }
            let found = all.iter().find(|(key, _)| *key == name);
            Some(found.unwrap().1.to_owned())
        })
    };
    assert_eq!(read("", None), Ok(settings()));
    for (name, _) in all {
        for value in [
            None,
            Some(""),
            Some("a\"b"),
            Some("a, size=1"),
            Some("a\nb"),
            Some("-1"),
        ] {
            let is_name = !name.ends_with("MIB") && !name.ends_with("WAIT_S");
            if value == Some("-1") && is_name {
                continue;
            }
            assert_eq!(read(name, value), Err(name), "{value:?}");
        }
    }
}

#[test]
fn an_unknown_boot_disk_is_left_alone() {
    let mut card = Card::written(512, true);
    card.world.write("/proc/cmdline", "root=/dev/sdb3\n");
    assert_eq!(card.run(), Some(true));
    assert_eq!(card.calls, [""; 0]);
    card.world.write("/proc/cmdline", "root=/dev/mmcblk1p3\n");
    card.world
        .write("/sys/class/block/mmcblk1/device/type", "MMC\n");
    assert_eq!(card.run(), Some(true));
    assert_eq!(card.calls, [""; 0]);
}

#[test]
fn a_started_tool_reads_what_later_calls_write() {
    let world = World::new("started");
    let root = world.root();
    let out = world.path("/out");
    world.folder("/run/thimsy/log");
    let tar = format!("echo unpacking; cat > '{}'", out.display());
    let slow = format!(
        "echo \"$1 $2\" >> '{}'; shift 2; exec \"$@\"",
        world.path("/slow").display()
    );
    world.tool("tar", &tar);
    world.tool("thimsy-readahead", &slow);
    world.tool("dd", "echo \"$1\"; echo a message >&2; [ \"$1\" != 3 ]");
    let mut tools = Tools::new(&root);
    let piece = |number: &str| Call::new("dd", [number]).into_started();
    assert!(!tools.finish()); // none was started
    assert_eq!(tools.run(piece("0")), None);
    assert!(tools.start(Call::new("tar", ["-x"])));
    assert!(tools.run(piece("1")).is_some() && tools.run(piece("2")).is_some());
    assert_eq!(tools.run(piece("3")), None);
    assert!(tools.finish() && !tools.finish());
    assert_eq!(world.read("/out"), "1\n2\n3\n");
    assert_eq!(world.read("/slow"), "--run -\n");
    // Without it, at the tool's own priority.
    std::fs::remove_file(world.tools().join("thimsy-readahead")).unwrap();
    assert!(tools.start(Call::new("tar", ["-x"])));
    assert!(tools.run(piece("4")).is_some() && tools.finish());
    assert_eq!(world.read("/out"), "4\n");
    assert_eq!(
        world.read("/run/thimsy/log/firstboot.log"),
        "unpacking\n".repeat(2)
    );
    // One that ends early ends what writes to it, and says itself what became of the rest.
    world.tool("dd", "exec head -c 1000000 /dev/zero");
    for (status, is_well) in [(0, true), (1, false)] {
        world.tool("tar", &format!("exit {status}"));
        assert!(tools.start(Call::new("tar", ["-x"])));
        assert_eq!(tools.run(piece("5")), None);
        assert_eq!(tools.finish(), is_well);
    }
    assert!(!tools.start(Call::new("no-such-tool", [""])));
    assert_eq!(tools.run(piece("6")), None);
    assert!(!tools.finish());
}

#[test]
fn one_at_a_time() {
    let mut card = Card::written(512, false);
    card.world.folder("/run/thimsy/boot/firstboot.lock");
    assert_eq!(card.run(), Some(true));
    assert_eq!(card.calls, [""; 0]);
}
