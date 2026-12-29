// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The power goes at each write to the card in turn: the write is torn, or lost whole, and nothing comes after it. The
//! card must then boot either the system it had or the whole new one, and the next steps must work on it.

use super::*;
use crate::updater::{commit, settle};

const LATER: &str = "aaaaaaaa-2222-3333-4444-555555555555";

/// Copies the card, to start again from it.
struct Saved(Vec<u8>);

impl Saved {
    fn of(unit: &Unit) -> Self {
        Self(std::fs::read(unit.card()).unwrap())
    }

    fn put_back(&self, unit: &Unit) {
        std::fs::write(unit.card(), &self.0).unwrap();
    }
}

/// The system that an entry pair names on the card.
fn system(unit: &Unit, boot: &str, root: &str, images: &Images) -> bool {
    let table = unit.table();
    let [boot, root] = [boot, root].map(|name| {
        let entry = table.entry(table.find(name).unwrap());
        entry.first * SECTOR / MIB
    });
    unit.holds(boot, &images.boot) && unit.holds(root, &images.root)
}

/// Images of a few chunks, for tests that write them a hundred times.
fn small(seed: u8) -> Images {
    let mut images = Images::new(seed);
    images.uboot.truncate(100 << 10);
    images.boot.truncate(130 << 10);
    images.root.truncate(190 << 10);
    images
}

fn each_cut(mut test: impl FnMut(u32, usize) -> bool) -> u32 {
    let mut cuts = 0;
    for write in 0.. {
        // One that is lost, two that are torn, and one that is whole, with the power gone before the flush.
        for eighths in [0, 1, 5, 8] {
            if !test(write, eighths) {
                return cuts;
            }
            cuts += 1;
        }
    }
    cuts
}

/// The first update, and one over an update that still waits.
#[test]
fn a_cut_during_apply_leaves_a_card_that_boots() {
    let unit = Unit::new();
    let o = unit.options();
    let waiting = small(110);
    let images = small(120);
    let fresh = Saved::of(&unit);
    for earlier in [false, true] {
        fresh.put_back(&unit);
        unit.boot_from(12, false);
        if earlier {
            apply(&o, &unit.update_file(&waiting, With::Uboot)).unwrap();
        }
        let start = Saved::of(&unit);
        let file = unit.update_file(&images, With::Uboot);
        let cuts = each_cut(|write, eighths| {
            start.put_back(&unit);
            unit.boot_from(12, false);
            unit.set_boot_id(FIRST_BOOT);
            let cut = power::cut(write, eighths, || drop(apply(&o, &file)));
            let at = format!("write {write}, {eighths}/8, earlier {earlier}");
            // The system that was there is there still, by its plain names.
            assert!(system(&unit, "boot", "root", &unit.installed), "{at}");
            assert!(unit.holds(8, &unit.installed.uboot), "{at}");
            unit.set_boot_id(LATER);
            if unit.uboot_boot() {
                // A trial boots only a whole system: this one, or the earlier one if none of it was written over.
                let whole = |images| system(&unit, "boot_next", "root_next", images);
                assert!(whole(&images) || earlier && whole(&waiting), "{at}");
                let next = unit.table();
                let next = next.entry(ROOT_NEXT).first * SECTOR / MIB;
                unit.boot_from(next, true);
                assert_eq!(what(commit(&o)), "installed", "{at}");
            } else {
                settle(&o).unwrap();
                assert_eq!(unit.record().state, State::None, "{at}");
                assert!(!unit.table().entry(ROOT_NEXT).used(), "{at}");
                // And the update can be written again.
                assert_eq!(what(apply(&o, &file)), "ready", "{at}");
            }
            cut
        });
        assert!(cuts > 40, "{cuts}");
    }
}

/// The one place where a cut can leave no card that boots is the copy of a new U-Boot (linux/docs/update.md). Every other
/// one leaves a trial that commits at its next boot, or the new system.
#[test]
fn a_cut_during_commit_leaves_the_new_system() {
    let unit = Unit::new();
    let o = unit.options();
    let images = small(130);
    apply(&o, &unit.update_file(&images, With::Uboot)).unwrap();
    unit.boot_the_trial(LATER, 14);
    let start = Saved::of(&unit);
    let cuts = each_cut(|write, eighths| {
        start.put_back(&unit);
        unit.boot_from(14, true);
        let cut = power::cut(write, eighths, || drop(commit(&o)));
        let at = format!("write {write}, {eighths}/8");
        if unit.uboot_boot() {
            assert!(system(&unit, "boot_next", "root_next", &images), "{at}");
            assert!(system(&unit, "boot", "root", &unit.installed), "{at}");
            unit.boot_from(14, true);
            assert_eq!(what(commit(&o)), "installed", "{at}");
        } else {
            unit.boot_from(14, false);
            unit.set_boot_id("bbbbbbbb-2222-3333-4444-555555555555");
            assert_eq!(what(settle(&o)), "none", "{at}");
        }
        assert!(system(&unit, "boot", "root", &images), "{at}");
        assert!(unit.holds(8, &images.uboot), "{at}");
        assert_eq!(unit.record().state, State::None, "{at}");
        assert!(!unit.table().entry(ROOT_NEXT).used(), "{at}");
        cut
    });
    assert!(cuts > 20, "{cuts}");
}

/// After three boots that failed.
#[test]
fn a_cut_during_settle_leaves_the_old_system() {
    let unit = Unit::new();
    let o = unit.options();
    apply(&o, &unit.update_file(&small(140), With::Uboot)).unwrap();
    unit.set_boot_id(LATER);
    assert_eq!(
        [(); 4].map(|()| unit.uboot_boot()),
        [true, true, true, false]
    );
    let start = Saved::of(&unit);
    let cuts = each_cut(|write, eighths| {
        start.put_back(&unit);
        let cut = power::cut(write, eighths, || drop(settle(&o)));
        let at = format!("write {write}, {eighths}/8");
        assert!(!unit.uboot_boot(), "{at}");
        settle(&o).unwrap();
        assert!(system(&unit, "boot", "root", &unit.installed), "{at}");
        assert_eq!(unit.record().state, State::None, "{at}");
        assert!(!unit.table().entry(ROOT_NEXT).used(), "{at}");
        cut
    });
    assert!(cuts >= 20, "{cuts}");
}
