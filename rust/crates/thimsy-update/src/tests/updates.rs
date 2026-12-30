// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The updater and the start system: what is refused, with nothing written; files that lead over several versions; what is
//! on the games drive changed, gone or swapped between the two starts; the last way out; two cards; and the record and
//! table as others read them.

use std::cell::{Cell, RefCell};
use std::os::unix::fs::symlink;
use std::rc::Rc;

use super::watch::Watch;
use super::*;
use crate::card::first_start_done;
use crate::record::Step;
use crate::starter::{Say, cards_of, start_system};
use crate::updater::status;

/// Told of each write of a step: its file and where it starts.
type OnWrite = Box<dyn Fn(&str, u64, usize)>;

pub struct Hook(pub OnWrite);

impl Hook {
    pub fn new(on_write: impl Fn(&str, u64, usize) + 'static) -> Rc<Self> {
        Rc::new(Self(Box::new(on_write)))
    }
}

impl Watch for Hook {
    fn before_write(&self, path: &str, _: &fs::File, at: u64, data: &[u8]) -> Result<(), String> {
        (self.0)(path, at, data.len());
        Ok(())
    }
}

pub fn shown(path: &Path) -> String {
    path.to_str().unwrap().into()
}

fn mkfifo(path: &Path) {
    let done = std::process::Command::new("mkfifo").arg(path).status();
    assert!(done.unwrap().success());
}

/// The versions the tests go between, and a device with the first.
pub struct Bench {
    pub v1: Version,
    pub v2: Version,
    pub v3: Version,
    pub d: Device,
}

impl Bench {
    fn new() -> Self {
        let v1 = Version::new("0.1.0", 1, 40);
        Self {
            d: Device::new(&v1),
            v1,
            v2: Version::new("0.2.0", 2, 44),
            v3: Version::new("0.3.0", 3, 36),
        }
    }

    /// The step from the first version to the second, on the drive.
    fn step_file(&self) -> PathBuf {
        self.d.file(&step(&self.v1, &self.v2), &self.v2, "u")
    }

    /// An apply that must say no: with this reason, and the card and the drive as they were.
    #[track_caller]
    pub fn refused(&self, file: &Path, want: &str) {
        let before = read(&self.d.disk);
        assert_eq!(reason(self.d.apply(file)), want);
        assert!(read(&self.d.disk) == before, "the card was written");
        assert!(!self.d.there(NEW) && !self.d.there(BACKUP));
    }

    #[track_caller]
    pub fn prepare(&self, contents: &Contents, to: &Version) {
        let file = self.d.file(contents, to, "u");
        assert_eq!(what(self.d.apply(&file)), "ready");
    }

    #[track_caller]
    fn prepare_step(&self) {
        self.prepare(&step(&self.v1, &self.v2), &self.v2);
    }

    /// The start system's turn, as the loader starts it.
    #[track_caller]
    pub fn install(&self) -> End {
        self.install_and_hear().0
    }

    /// And what it said, each once.
    #[track_caller]
    fn install_and_hear(&self) -> (End, Vec<Say>) {
        assert_eq!(self.d.loader(), Boot::Start);
        self.d.booted(Boot::Start);
        let said = RefCell::new(vec![]);
        let o = starter::Options {
            say: Box::new(|what, percent| {
                assert!(percent <= 100);
                let mut said = said.borrow_mut();
                if said.last() != Some(&what) {
                    said.push(what);
                }
            }),
            ..self.d.start_options()
        };
        let end = start_system(&o);
        drop(o);
        (end, said.into_inner())
    }

    #[track_caller]
    pub fn trial(&self, v: &Version) {
        assert_eq!(self.d.loader(), Boot::Trial);
        self.d.booted(Boot::Trial);
        assert_eq!(self.d.runs(Boot::Trial, &[v]), Some(0));
    }

    #[track_caller]
    pub fn three_trials(&self, v: &Version) {
        for _ in 0..3 {
            self.trial(v);
        }
    }

    /// Installed by the start system, and none of its three starts was kept.
    #[track_caller]
    pub fn installed_and_failed(&self, v: &Version) {
        assert_eq!(self.install(), End::Restart);
        self.three_trials(v);
    }

    /// A normal start that runs this version, and what settle says of the update. The version it says.
    #[track_caller]
    pub fn normal(&self, v: &Version, want: &str) -> Vec<u8> {
        assert_eq!(self.d.loader(), Boot::Normal);
        self.d.booted(Boot::Normal);
        assert_eq!(self.d.runs(Boot::Normal, &[v]), Some(0));
        let done = self.d.settle().unwrap();
        assert_eq!(done.what, want);
        assert!(self.d.clean());
        assert_eq!(what(self.d.settle()), "none"); // said once
        done.version
    }

    #[track_caller]
    fn whole_way(&self, contents: &Contents, to: &Version) {
        self.prepare(contents, to);
        assert_eq!(self.install(), End::Restart);
        self.trial(to);
        assert_eq!(what(self.d.commit()), "installed");
        assert!(self.d.clean());
        self.d.version.set(to.name);
        self.normal(to, "none");
    }
}

#[test]
fn a_step_a_whole_file_and_the_way_between_the_halves() {
    let b = Bench::new();
    let boot = || b.d.table().entry(BOOT_ENTRY).first;
    assert_eq!(what(b.d.settle()), "none");
    b.whole_way(&step(&b.v1, &b.v2), &b.v2);
    assert_eq!(boot(), lba(HALF_B));
    b.whole_way(&whole(&b.v3), &b.v3);
    assert_eq!(boot(), lba(HALF_A));
}

#[test]
fn the_start_system_says_what_it_does() {
    let b = Bench::new();
    b.prepare_step();
    let (_, said) = b.install_and_hear();
    assert_eq!(said, [Say::Checking, Say::Installing, Say::Verifying]);
    b.three_trials(&b.v2);
    let (_, said) = b.install_and_hear();
    assert_eq!(said, [Say::Checking, Say::PuttingBack, Say::Verifying]);
    b.normal(&b.v1, "rolled-back");
}

#[test]
fn the_rest_of_the_card_is_not_touched() {
    let b = Bench::new();
    let (before, table) = (read(&b.d.disk), b.d.table());
    b.whole_way(&step(&b.v1, &b.v2), &b.v2);
    let after = read(&b.d.disk);
    assert_eq!(before.len(), after.len());
    for (from, to) in [
        (34 * SECTOR, OFFSET_B), // the loader's first part
        (OFFSET_B + SECTOR, OFFSET_A),
        (OFFSET_A + SECTOR, HALF_B * MIB), // the loader, the old boot half
        (13 * MIB, DISK_MIB * MIB - 33 * SECTOR), // settings, info, games
    ] {
        let part = from as usize..to as usize;
        assert!(before[part.clone()] == after[part], "{from} to {to}");
    }
    for n in [1, 3, 4, 5, 6] {
        let (old, now) = (table.entry(n), b.d.table().entry(n).clone());
        assert_eq!((old.first, old.unique), (now.first, now.unique));
    }
}

#[test]
fn refusals_write_nothing() {
    let b = Bench::new();
    let d = &b.d;
    let named = |name: &str| d.games.join(format!("{name}.update.tar"));
    // Nothing leads to 0.2.0 yet.
    b.refused(&d.file(&step(&b.v2, &b.v3), &b.v3, "from2"), "start:0.2.0");
    let good = b.step_file();
    b.refused(&named("none"), "nofile");
    put(&named("text"), "hello");
    b.refused(&named("text"), "damaged");
    fs::create_dir(named("folder")).unwrap();
    b.refused(&named("folder"), "nofile");
    mkfifo(&named("pipe"));
    b.refused(&named("pipe"), "nofile");

    let good_step = step(&b.v1, &b.v2);
    let with = |change: fn(&mut Contents)| {
        let mut contents = good_step.clone();
        change(&mut contents);
        d.file(&contents, &b.v2, "changed")
    };
    b.refused(&with(|c| c.layout = "rk3566-test1g"), "layout");
    let manifest = b"format=1\nlayout=rk3566-1\n";
    let old = [
        ("manifest", &manifest[..]),
        ("boot.img", &b.v2.boot),
        ("root.erofs", &b.v2.root),
    ];
    put(&named("old"), tar(old));
    b.refused(&named("old"), "layout");
    b.refused(&with(|c| c.device = OTHER_DEVICE), "device");
    b.refused(&with(|c| c.extra += "loader=2\n"), "loader");
    b.refused(&with(|c| c.extra += "needs=wings\n"), "needs");

    // A byte of the system's blocks, of the boot half and of the map, and a file cut short.
    let archive = read(&good);
    for part in [&good_step.blocks, &b.v2.boot, &good_step.map] {
        let at = archive.windows(part.len()).position(|w| w == part).unwrap();
        let mut bad = archive.clone();
        bad[at + part.len() / 2] ^= 4;
        put(&named("bad"), bad);
        b.refused(&named("bad"), "damaged");
    }
    put(&named("bad"), &archive[..archive.len() / 2]);
    b.refused(&named("bad"), "damaged");

    // More than the card's system entry.
    let e = Device::new(&b.v1);
    let big = Version::new("0.9.0", 9, 300);
    assert_eq!(reason(e.apply(&e.file(&whole(&big), &big, "u"))), "layout");
    assert!(e.clean());
}

#[test]
fn what_the_device_must_be() {
    let b = Bench::new();
    let d = &b.d;
    let file = b.step_file();
    let boot_disk = "BOOT_DISK=mmcblk1\nROOT_PART=mmcblk1p3\n";
    d.put("run/thimsy/bootdisk", format!("{boot_disk}BOOT_EMMC=1\n"));
    b.refused(&file, "emmc");
    d.put("run/thimsy/bootdisk", "BOOT_DISK=../sda\n");
    b.refused(&file, "nodisk");
    d.put("run/thimsy/bootdisk", boot_disk);
    let start = "sys/class/block/mmcblk1p3/start";
    d.put(start, "999\n");
    b.refused(&file, "layout");
    d.put(start, format!("{}\n", lba(ROOT_MIB)));

    d.put("storage/.factory-reset", "");
    b.refused(&file, "reset");
    fs::remove_file(d.dir.join("storage/.factory-reset")).unwrap();

    let power = |name: &str, value: &str| {
        d.put(
            &format!("sys/class/power_supply/{name}"),
            format!("{value}\n"),
        );
    };
    power("battery/type", "Battery");
    power("battery/capacity", "29");
    power("battery/status", "Discharging");
    b.refused(&file, "battery");
    power("usb/type", "USB");
    power("usb/online", "1");
    d.apply(&file).unwrap();
    power("usb/online", "0");
    power("battery/capacity", "30");
    d.apply(&file).unwrap(); // again: the earlier one is replaced
    assert_eq!(b.install(), End::Restart);
    b.trial(&b.v2);
    assert_eq!(reason(d.apply(&file)), "busy");
    d.commit().unwrap();
}

#[test]
fn the_games_drive() {
    let b = Bench::new();
    let (d, file) = (&b.d, b.step_file());
    let line = |device: &str, root: &str, at: &str, how: &str, kind: &str| {
        format!("31 1 {device} {root} {at} {how},nosuid shared:3 - {kind} /dev/x rw\n")
    };
    let usual = "/storage/THIMSY";
    for no in [
        String::new(),
        line("179:6", "/", usual, "ro", "exfat"),
        line("8:1", "/", usual, "rw", "exfat"),
        line("179:6", "/", usual, "rw", "fuseblk"),
        line("179:6", "/roms", usual, "rw", "exfat"),
    ] {
        d.put("proc/self/mountinfo", no);
        b.refused(&file, "nodrive");
    }
    let other = d.dir.join("storage/MY GAMES");
    fs::create_dir(&other).unwrap();
    let mounts = line("179:6", "/roms", "/roms", "rw", "exfat")
        + &line("179:6", "/", "/storage/MY\\040GAMES", "rw", "ext4");
    d.put("proc/self/mountinfo", mounts);
    d.apply(&file).unwrap();
    assert!(other.join("Linux/var/update/system.new").exists());
}

#[test]
fn a_link_in_place_of_the_update_folder_is_not_followed() {
    let b = Bench::new();
    let (d, file) = (&b.d, b.step_file());
    let (elsewhere, folder) = (d.dir.join("elsewhere"), d.games.join(folder::UPDATE));
    fs::create_dir(&elsewhere).unwrap();
    fs::create_dir_all(folder.parent().unwrap()).unwrap();
    symlink(&elsewhere, &folder).unwrap();
    assert_eq!(reason(d.apply(&file)), "nodrive");
    assert!(!elsewhere.join(NEW).exists());
    fs::remove_file(&folder).unwrap();
    // A folder and a link where the files go: what can be cleared is, and nothing is written through.
    fs::create_dir_all(d.left(NEW)).unwrap();
    symlink(elsewhere.join("victim"), d.left(BACKUP)).unwrap();
    d.apply(&file).unwrap();
    assert!(!elsewhere.join("victim").exists());
}

#[test]
fn several_steps_behind() {
    let b = Bench::new();
    b.d.file(&step(&b.v1, &b.v2), &b.v2, "a");
    b.d.file(&step(&b.v2, &b.v1), &b.v1, "back"); // a ring of steps ends too
    let last = b.d.file(&step(&b.v2, &b.v3), &b.v3, "b");
    b.d.apply(&last).unwrap();
    b.install();
    b.trial(&b.v3);
    b.d.commit().unwrap();
    b.normal(&b.v3, "none");
}

/// The running system is none of these; the step's start lies beside it as a whole file. Only the whole file itself helps
/// then: a chain begins at the running system.
#[test]
fn a_whole_file_does_not_begin_the_way() {
    let b = Bench::new();
    b.d.file(&whole(&b.v2), &b.v2, "whole");
    b.refused(&b.d.file(&step(&b.v2, &b.v3), &b.v3, "b"), "start:0.2.0");
}

#[test]
fn a_step_whose_kernel_is_the_old_one() {
    let same = |v: Version| Version {
        boot: Version::boot(7000),
        ..v
    };
    let old = same(Version::new("1.0", 5, 30));
    let new = same(Version::new("1.1", 6, 30));
    let d = Device::new(&old);
    d.apply(&d.file(&step(&old, &new), &new, "u")).unwrap();
    assert_eq!((d.loader(), d.start()), (Boot::Start, End::Restart));
    assert_eq!(d.loader(), Boot::Trial);
    assert_eq!(d.runs(Boot::Trial, &[&new]), Some(0));
}

#[test]
fn the_drive_is_anyones() {
    let b = Bench::new();
    let real = |d: &Device| d.games.join("real");
    type Change = fn(&Path, &Path, Vec<u8>);
    let changes: [Change; 6] = [
        |_, _, _| {}, // deleted
        |path, _, mut data| {
            let middle = data.len() / 2;
            data[middle] ^= 1;
            put(path, data);
        },
        |path, _, data| put(path, &data[..data.len() - 4096]), // cut short
        |path, _, _| fs::create_dir(path).unwrap(),
        |path, _, _| mkfifo(path),
        |path, real, data| {
            // a link to the real bytes
            put(real, data);
            symlink(real, path).unwrap();
        },
    ];
    for (i, change) in changes.iter().enumerate() {
        for name in [NEW, BACKUP] {
            let d = Device::new(&b.v1);
            let file = d.file(&step(&b.v1, &b.v2), &b.v2, "u");
            d.apply(&file).unwrap();
            fs::remove_file(file).unwrap();
            let path = d.left(name);
            let data = read(&path);
            fs::remove_file(&path).unwrap();
            change(&path, &real(&d), data);
            let system = || {
                let mut system = vec![0; MIB as usize];
                d.card().read(ROOT_MIB * MIB, &mut system).unwrap();
                system
            };
            let before = system();
            assert_eq!((d.loader(), d.start()), (Boot::Start, End::Restart));
            assert_eq!(d.loader(), Boot::Normal, "{name}, {i}");
            d.booted(Boot::Normal);
            assert_eq!(d.runs(Boot::Normal, &[&b.v1]), Some(0));
            assert!(system() == before, "{name}, {i}");
            assert_eq!(what(d.settle()), "not-installed");
        }
    }
    // The two swapped.
    b.prepare_step();
    let (new, backup, aside) = (b.d.left(NEW), b.d.left(BACKUP), b.d.games.join("x"));
    fs::rename(&new, &aside).unwrap();
    fs::rename(&backup, &new).unwrap();
    fs::rename(&aside, &backup).unwrap();
    b.install();
    b.normal(&b.v1, "not-installed");
}

const OLD_FILE: &str = "thimsy-linux-0.1.0-full-anbernic-rg-arc-d.update.tar";

/// The backup goes while the new system is on trial, and the new system does not start: the drive has neither, so it gets
/// three more starts, and then a file from a computer helps.
#[test]
fn the_last_way_out() {
    let b = Bench::new();
    let d = &b.d;
    b.prepare_step();
    fs::remove_file(d.games.join("u.update.tar")).unwrap();
    assert_eq!(b.install(), End::Restart);
    fs::remove_file(d.left(BACKUP)).unwrap();
    b.three_trials(&b.v2);
    b.installed_and_failed(&b.v2);
    for _ in 0..2 {
        let (end, said) = b.install_and_hear();
        assert_eq!(end, End::NeedFile(OLD_FILE.into()));
        assert_eq!(said.last(), Some(&Say::NeedFile));
    }
    // A step, another device's file, another version and a damaged one do not help.
    d.file(&step(&b.v2, &b.v1), &b.v1, "step");
    let other = Contents {
        device: OTHER_DEVICE,
        ..whole(&b.v1)
    };
    d.file(&other, &b.v1, "device");
    d.file(&whole(&b.v3), &b.v3, "v3");
    let damaged = d.file(&whole(&b.v1), &b.v1, "damaged");
    let mut data = read(&damaged);
    let near_the_end = data.len() - 5000;
    data[near_the_end] ^= 0x20;
    put(&damaged, data);
    assert_eq!(b.install(), End::NeedFile(OLD_FILE.into()));
    // The right one does, whatever it is called, in each of the three places.
    d.file(&whole(&b.v1), &b.v1, "Download/some name (1)");
    assert_eq!(b.install(), End::Restart);
    b.normal(&b.v1, "rolled-back");
}

#[test]
fn the_last_way_out_takes_the_new_version_too() {
    let b = Bench::new();
    b.prepare_step();
    assert_eq!(b.install(), End::Restart);
    fs::remove_file(b.d.left(BACKUP)).unwrap();
    b.three_trials(&b.v2);
    b.installed_and_failed(&b.v2);
    b.d.file(&whole(&b.v2), &b.v2, "Linux/var/update/again");
    assert_eq!(b.install(), End::Restart);
    b.trial(&b.v2);
    b.d.commit().unwrap();
    b.normal(&b.v2, "none");
}

#[test]
fn without_a_way_back() {
    let mut b = Bench::new();
    b.d.without_backup = true;
    b.refused(&b.step_file(), "start:0.1.0");
    b.prepare(&whole(&b.v2), &b.v2);
    assert!(!b.d.there(BACKUP));
    b.installed_and_failed(&b.v2);
    assert_eq!(b.install(), End::Restart); // its second three starts
    b.trial(&b.v2);
    b.d.commit().unwrap();
    b.normal(&b.v2, "none");
}

/// The file it was installed from lies on the drive still. It is written once more, and then the old version's is asked for
/// and taken, whichever of the two names comes first.
#[test]
fn the_last_way_out_does_not_go_round_in_circles() {
    let mut b = Bench::new();
    b.d.without_backup = true;
    b.d.apply(&b.d.file(&whole(&b.v2), &b.v2, "a-new")).unwrap();
    for _ in 0..3 {
        // Installed; its second three starts; written once more.
        b.installed_and_failed(&b.v2);
    }
    assert_eq!(b.install(), End::NeedFile(OLD_FILE.into()));
    b.d.file(&whole(&b.v1), &b.v1, "z-old");
    assert_eq!(b.install(), End::Restart);
    b.normal(&b.v1, "rolled-back");
}

/// The old system was back whole when the power went, and system.bak is gone at the next start.
#[test]
fn the_result_survives_a_cut_after_the_restore() {
    let b = Bench::new();
    b.prepare_step();
    b.installed_and_failed(&b.v2);
    assert_eq!(b.d.loader(), Boot::Start);
    let (disk, restored) = (shown(&b.d.disk), Cell::new(false));
    let hook = Hook::new(move |path, at, length| {
        if path != disk {
            return;
        }
        if restored.get() && at + length as u64 <= 8 * MIB {
            watch::power_off(); // the record that says so
        }
        restored.set(restored.get() || at == ROOT_MIB * MIB + 65536);
    });
    let done = watch::until_off(|| watch::with(hook, || b.d.start()));
    assert_eq!(done, None, "not cut");
    fs::remove_file(b.d.left(BACKUP)).unwrap();
    assert_eq!(b.install(), End::Restart);
    b.normal(&b.v1, "rolled-back");
}

/// A record that calls the old system longer than its entry must not have the settings written over.
#[test]
fn a_restore_stays_inside_the_systems_entry() {
    let b = Bench::new();
    b.prepare_step();
    b.installed_and_failed(&b.v2);
    let longer = Version::new("0.1.0", 9, 300); // 1.2 MiB; the entry has 1
    put(&b.d.left(BACKUP), &longer.root);
    b.d.change_record(|record| {
        record.backup.size = longer.root.len() as u64;
        record.backup.sha = sha256_hex(&longer.root);
    });
    let behind = || read(&b.d.disk).split_off(13 * MIB as usize);
    let before = behind();
    assert_eq!(b.install(), End::Restart);
    assert!(behind() == before);
}

#[test]
fn five_attempts_then_the_old_system_goes_back() {
    let b = Bench::new();
    b.prepare_step();
    for i in 0..5 {
        assert_eq!(b.d.loader(), Boot::Start);
        let (disk, writes) = (shown(&b.d.disk), Cell::new(0));
        let hook = Hook::new(move |path, _, _| {
            writes.update(|n| n + u32::from(path == disk));
            if writes.get() == 5 {
                watch::power_off(); // after the two records, in the system
            }
        });
        let done = watch::until_off(|| watch::with(hook, || b.d.start()));
        assert_eq!(done, None, "{i}");
    }
    assert_eq!(b.install(), End::Restart);
    b.normal(&b.v1, "not-installed");
}

/// Runs an apply; the first write to system.new comes after `change`.
fn apply_while(d: &Device, file: &Path, change: impl Fn() + 'static) -> Outcome {
    let (new, once) = (shown(&d.left(NEW)), Rc::new(Cell::new(false)));
    let seen = Rc::clone(&once);
    let hook = Hook::new(move |path, _, _| {
        if path == new && !once.replace(true) {
            watch::without(&change);
        }
    });
    let done = watch::with(hook, || d.apply(file));
    assert!(seen.get());
    done
}

/// A computer or the format page changes the games entry while an update is on its way.
#[test]
fn other_entries_are_taken_as_they_are_then() {
    let b = Bench::new();
    let file = b.step_file();
    let disk = bytes(&b.d.disk).to_vec();
    let retype = move || {
        let card = Disk::open(&disk, true).unwrap();
        let mut table = Gpt::load(&card).unwrap();
        table.entry_mut(6).kind = LINUX_DATA;
        table.save(&card).unwrap();
    };
    apply_while(&b.d, &file, retype).unwrap();
    assert_eq!(b.d.table().entry(6).kind, LINUX_DATA);
    b.install();
    b.trial(&b.v2);
    b.d.commit().unwrap();
    assert_eq!(b.d.table().entry(6).kind, LINUX_DATA);
}

#[test]
fn two_at_once() {
    let b = Bench::new();
    let file = b.step_file();
    let other = b.d.card();
    assert!(other.lock());
    b.refused(&file, "busy");
    assert_eq!(what(b.d.settle()), "none");
}

#[test]
fn a_prepared_update_waits_for_its_restart() {
    let b = Bench::new();
    b.prepare_step();
    assert_eq!(what(b.d.settle()), "none"); // Nano was started again meanwhile
    assert!(b.d.there(NEW));
    assert_eq!(b.d.loader(), Boot::Start);
}

#[test]
fn a_start_system_that_never_comes_up() {
    let b = Bench::new();
    b.prepare_step();
    for _ in 0..3 {
        assert_eq!(b.d.loader(), Boot::Start);
    }
    assert_eq!(b.normal(&b.v1, "not-installed"), b"");
}

#[test]
fn a_table_that_is_there_once() {
    let b = Bench::new();
    b.d.write_card(SECTOR, &[0; 33 * SECTOR as usize]);
    assert!(b.d.table().from_backup());
    assert_eq!(b.d.runs(Boot::Normal, &[&b.v1]), Some(0));
    b.d.settle().unwrap();
    assert!(b.d.clean());
}

/// The first start of a written card: D60firstboot replaces the image's GUIDs, makes the games entry, formats it and
/// retypes it, beside Nano and with programs that hold no lock of ours. A table saved over one of those steps is the older
/// one: with the games entry reserved again, the next start would format the player's drive.
#[test]
fn a_new_cards_table_is_the_first_starts_alone() {
    let b = Bench::new();
    let d = &b.d;
    d.as_written();
    let untouched = |when: &str| {
        let before = read(&d.disk);
        assert_eq!(what(d.settle()), "none", "{when}");
        assert!(read(&d.disk) == before, "{when}");
    };
    // A step of the script: into the primary table alone, so that the two differ as they do on a new card.
    let step = |change: fn(&mut Gpt)| {
        let mut end = [0; 33 * SECTOR as usize];
        let at = DISK_MIB * MIB - end.len() as u64;
        d.card().read(at, &mut end).unwrap();
        d.change_table(change);
        d.write_card(at, &end);
    };
    untouched("as written");
    step(|table| (1..=5).for_each(|n| table.entry_mut(n).unique.0[7] = 0x40));
    untouched("no games entry yet");
    step(|table| *table.entry_mut(6) = entry("games", RESERVED, 15, 1));
    untouched("the games entry is made and not formatted");
    step(|table| table.entry_mut(6).kind = BASIC);
    untouched("info is still a drive");
    step(|table| table.entry_mut(5).kind = RESERVED);
    assert_eq!(what(d.settle()), "none"); // the script has nothing left to write
    assert!(d.clean());
    assert_eq!(d.table().entry(6).name, "games");
}

#[test]
fn when_the_first_start_is_done() {
    let b = Bench::new();
    let mut table = b.d.table();
    assert!(first_start_done(&table));
    *table.entry_mut(6) = entry("MY DRIVE", BASIC, 15, 1);
    *table.entry_mut(5) = entry("info", BASIC, 14, 1);
    assert!(first_start_done(&table)); // an entry of the user's: the script leaves both alone
    let root = &mut table.entry_mut(3).unique.0;
    (root[7], root[8]) = (0x5a, 0x91);
    assert!(!first_start_done(&table)); // one of the image's GUIDs is left
    let mut first = [0; 16];
    first[..9].copy_from_slice(&[1, 2, 3, 4, 5, 6, 7, 0x51, 0x92]);
    let mut pinned = Gpt::new(lba(DISK_MIB), Guid(first));
    *pinned.entry_mut(6) = entry("games", BASIC, 15, 1);
    assert!(!first_start_done(&pinned)); // the card's own GUID
}

#[test]
fn no_update_while_the_first_start_is_finished() {
    let b = Bench::new();
    let file = b.step_file();
    let lock = b.d.dir.join("run/thimsy/boot/firstboot.lock");
    fs::create_dir_all(&lock).unwrap();
    b.refused(&file, "busy");
    fs::remove_dir(&lock).unwrap();
    let before = b.d.table();
    // It begins while the files are made.
    let done = apply_while(&b.d, &file, move || fs::create_dir(&lock).unwrap());
    assert_eq!(reason(done), "busy");
    let after = b.d.table();
    assert!(boot_next(&after).is_none());
    assert_eq!(before.entry(6).unique, after.entry(6).unique);
}

/// The menu shows before the games drive is mounted: the two files go once it is, in this start or a later one.
#[test]
fn files_on_a_drive_that_comes_later() {
    let b = Bench::new();
    let d = &b.d;
    b.prepare_step();
    b.installed_and_failed(&b.v2);
    assert_eq!(b.install(), End::Restart);
    assert_eq!(d.loader(), Boot::Normal);
    d.booted(Boot::Normal);
    d.mount_games(false);
    let done = d.settle().unwrap();
    assert_eq!((done.what, done.files_left), ("rolled-back", true));
    for _ in 0..2 {
        assert_eq!(d.loader(), Boot::Normal);
        d.booted(Boot::Normal);
        let done = d.settle().unwrap();
        assert_eq!((done.what, done.files_left), ("none", true)); // it was said
        assert!(d.there(BACKUP) && d.there(NEW));
    }
    d.mount_games(true);
    assert!(!d.settle().unwrap().files_left);
    assert!(d.clean());
    d.mount_games(false);
    let before = read(&d.disk);
    assert!(!d.settle().unwrap().files_left); // no update behind it: no second look
    assert!(read(&d.disk) == before);
}

#[test]
fn files_left_by_a_commit_or_a_preparation_that_was_cut() {
    let b = Bench::new();
    let d = &b.d;
    b.prepare_step();
    assert_eq!(b.install(), End::Restart);
    b.trial(&b.v2);
    d.mount_games(false);
    let done = d.commit().unwrap();
    assert_eq!((done.what, done.files_left), ("installed", true));
    d.mount_games(true);
    assert!(!d.settle().unwrap().files_left); // still the start on trial, whose update is kept
    assert!(d.clean());

    let next = d.file(&step(&b.v2, &b.v3), &b.v3, "u");
    let new = shown(&d.left(NEW));
    let hook = Hook::new(move |path, _, _| {
        if path == new {
            watch::power_off();
        }
    });
    let done = watch::until_off(|| watch::with(hook, || d.apply(&next)));
    assert_eq!(done, None, "not cut");
    d.booted(d.loader());
    d.mount_games(false);
    assert!(d.settle().unwrap().files_left);
    d.mount_games(true);
    assert_eq!(what(d.settle()), "none");
    assert!(d.clean());
}

/// A loader that could not read the record starts the card's system in the middle of an update. What the start system needs
/// to go on is not cleared, and no other update begins.
#[test]
fn a_normal_start_in_the_middle_of_an_update_clears_nothing() {
    let b = Bench::new();
    let (d, file) = (&b.d, b.step_file());
    b.prepare_step();
    for step in [Step::Writing, Step::Trial, Step::Restoring] {
        d.change_record(|record| record.enter(step));
        d.booted(Boot::Normal);
        let before = read(&d.disk);
        assert_eq!(what(d.settle()), "none");
        assert_eq!(reason(d.apply(&file)), "busy");
        assert!(read(&d.disk) == before, "{}", step.name());
        assert!(d.there(BACKUP) && d.there(NEW));
    }
}

/// A card that was put together from its parts, not from the image, has zeros in the record's two places.
#[test]
fn a_card_that_never_had_a_record() {
    let b = Bench::new();
    for at in [OFFSET_A, OFFSET_B] {
        b.d.write_card(at, &[0; SECTOR as usize]);
    }
    assert!(!b.d.records().any());
    assert_eq!(what(b.d.settle()), "none");
    assert_eq!(b.d.runs(Boot::Normal, &[&b.v1]), Some(0));
    b.whole_way(&step(&b.v1, &b.v2), &b.v2);
}

#[test]
fn which_card_is_meant() {
    let b = Bench::new();
    b.prepare_step();
    let nonce = b.d.records().value.nonce;
    let (other, waiting) = (Device::new(&b.v1), Device::new(&b.v1));
    let file = waiting.file(&step(&b.v1, &b.v2), &b.v2, "u");
    waiting.apply(&file).unwrap();
    let small = b.d.dir.join("dev/small");
    put(&small, "x");
    let none = b.d.dir.join("dev/none");
    let cards = |paths: &[&PathBuf]| {
        let paths: Vec<_> = paths.iter().map(|p| bytes(p).to_vec()).collect();
        cards_of(&paths, nonce)
    };
    let (found, language) = cards(&[&other.disk, &b.d.disk, &waiting.disk, &small, &none]);
    assert_eq!(found, [bytes(&b.d.disk)]);
    assert_eq!(language.unwrap(), b"de-DE");
    assert!(cards(&[&other.disk]).0.is_empty());
    // The same card twice: a copy made on a computer.
    let copy = b.d.dir.join("dev/copy");
    put(&copy, read(&b.d.disk));
    assert_eq!(cards(&[&b.d.disk, &copy]).0.len(), 2);
}

#[test]
fn the_status() {
    let b = Bench::new();
    let status = || String::from_utf8(status(&b.d.options())).unwrap();
    assert!(status().contains("record.step=idle\n"));
    b.prepare_step();
    let status = status();
    for want in [
        "boot.half=a\n",
        "boot_next=1\n",
        "tables=same\n",
        "record.copies=same\n",
        "record.step=ready\n",
        "record.version=0.2.0\n",
        "trial_boot=0\n",
    ] {
        assert!(status.contains(want), "{want}{status}");
    }
}

/// The files that tools/mkupdate.py writes, a step and a whole one, install.
#[test]
fn files_of_the_release_tool() {
    let mut b = Bench::new();
    let stays = Prog::new("ppsspp", 3100, 401);
    let core = |length, seed| Prog::new("core-mgba", length, seed).core();
    b.v1.programs = vec![stays.clone(), core(3200, 402)];
    b.v2.programs = vec![stays, core(4200, 412)];
    let made = b.d.dir.join("made");
    let python = std::env::var_os("THIMSY_PYTHON").unwrap_or("python3".into());
    let run = |arguments: &[&str]| {
        let mut tool = std::process::Command::new(&python);
        tool.arg("-B").arg(source_dir().join("tools/mkupdate.py"));
        let ran = tool.args(arguments).current_dir(&made).output().unwrap();
        let said = String::from_utf8_lossy(&ran.stderr);
        assert!(ran.status.success(), "{said}");
    };
    for v in [&b.v1, &b.v2] {
        let name = |what: &str| format!("{}.{what}", v.name);
        let programs = made.join(name("programs"));
        put(&programs.join("programs.json"), v.list());
        for p in &v.programs {
            put(&programs.join("opt").join(p.path()), &p.data);
        }
        put(&made.join(name("boot")), &v.boot);
        put(&made.join(name("root")), &v.root);
        let (boot, root) = (name("boot"), name("root"));
        let (programs, out) = (name("programs"), name("update.tar"));
        run(&[
            "whole",
            "--layout",
            LAYOUT,
            "--device",
            DEVICE,
            "--family",
            "rk3566",
            "--version",
            v.name,
            "--boot",
            &boot,
            "--root",
            &root,
            "--programs",
            &programs,
            "--out",
            &out,
        ]);
    }
    let (from, to) = ("0.1.0.update.tar", "0.2.0.update.tar");
    run(&[
        "step",
        "--from",
        from,
        "--to",
        to,
        "--out",
        "step.update.tar",
    ]);
    for file in [to, "step.update.tar"] {
        let file = made.join(file);
        let d = Device::new(&b.v1);
        updater::check(&d.options(), bytes(&file)).unwrap();
        d.apply(&file).unwrap();
        assert!(b.v2.programs.iter().all(|p| d.has_program(p)));
        assert_eq!((d.loader(), d.start()), (Boot::Start, End::Restart));
        assert_eq!(d.loader(), Boot::Trial);
        assert_eq!(d.runs(Boot::Trial, &[&b.v2]), Some(0));
    }
}
