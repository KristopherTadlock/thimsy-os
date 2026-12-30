// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The programs on the games drive (linux/docs/programs.md): each version's own beside the other's until one is kept, the
//! ones a person removed or put there, a full drive, and getting them back.

use std::cell::{Cell, RefCell};
use std::ops::{Deref, DerefMut};
use std::os::unix::fs::{FileExt, MetadataExt, symlink};
use std::rc::Rc;

use super::updates::{Bench, Hook, shown};
use super::watch::Watch;
use super::*;
use crate::updater::{DRIVE_SPARE, get_programs};

fn prog(id: &'static str, n: u32) -> Prog {
    Prog::new(id, 3000 + 100 * n as usize, 400 + n)
}

fn files<'a>(programs: impl IntoIterator<Item = &'a Prog>) -> BTreeSet<String> {
    programs.into_iter().map(Prog::path).collect()
}

/// Three versions with programs: "ppsspp" never changes, the core changes in the second, "scummvm" in each, "old" is in the
/// first alone, "new" comes with the second.
struct Shelf(Bench);

impl Deref for Shelf {
    type Target = Bench;
    fn deref(&self) -> &Bench {
        &self.0
    }
}

impl DerefMut for Shelf {
    fn deref_mut(&mut self) -> &mut Bench {
        &mut self.0
    }
}

/// Says that this much is free, where there is more.
struct Free(u64);

impl Watch for Free {
    fn free(&self, bytes: u64) -> u64 {
        bytes.min(self.0)
    }
}

impl Shelf {
    fn new() -> Self {
        let (ppsspp, retroarch) = (prog("ppsspp", 1), prog("retroarch", 3));
        let (core, new) = (prog("core-mgba", 12).core(), prog("new", 16));
        let v1 = Version::new("0.1.0", 1, 40).with(vec![
            ppsspp.clone(),
            prog("core-mgba", 2).core(),
            retroarch.clone(),
            prog("scummvm", 4),
            prog("old", 5),
        ]);
        let later = |n| {
            let scummvm = prog("scummvm", n);
            vec![
                ppsspp.clone(),
                core.clone(),
                retroarch.clone(),
                scummvm,
                new.clone(),
            ]
        };
        Self(Bench {
            d: Device::new(&v1),
            v1,
            v2: Version::new("0.2.0", 2, 44).with(later(14)),
            v3: Version::new("0.3.0", 3, 36).with(later(24)),
        })
    }

    fn take(&self, p: &Prog) {
        fs::remove_file(self.d.program(p)).unwrap();
    }

    #[track_caller]
    fn has<'a>(&self, programs: impl IntoIterator<Item = &'a Prog>) {
        for p in programs {
            assert!(self.d.has_program(p), "{}", p.path());
        }
    }

    /// Exactly these, whole.
    #[track_caller]
    fn only(&self, programs: &[Prog]) {
        assert_eq!(self.d.program_files(), files(programs));
        self.has(programs);
    }

    /// The prepared update is installed, starts and is kept.
    #[track_caller]
    fn kept(&self, v: &Version) {
        assert_eq!(self.install(), End::Restart);
        self.trial(v);
        self.d.running_list(v);
        self.d.commit().unwrap();
        self.d.version.set(v.name);
        assert!(self.d.clean());
    }

    #[track_caller]
    fn get(&self, file: &Path, group: &str) -> String {
        match get_programs(&self.d.options(), bytes(file), group.as_bytes()) {
            Ok(done) => done.what.into(),
            Err(failed) => String::from_utf8(failed.reason).unwrap(),
        }
    }
}

#[test]
fn new_files_beside_the_old_until_it_is_kept() {
    let b = Shelf::new();
    let update = step(&b.v1, &b.v2);
    assert_eq!(update.programs.len(), 3);
    b.prepare(&update, &b.v2);
    b.has(&b.v1.programs);
    b.has(&b.v2.programs);
    b.kept(&b.v2);
    b.only(&b.v2.programs);
    assert!(!b.d.opt().join("old").exists()); // the folder of a program that is no more
    // And from a whole file.
    b.prepare(&whole(&b.v3), &b.v3);
    b.kept(&b.v3);
    b.only(&b.v3.programs);
}

#[test]
fn the_new_ones_go_after_a_trial_that_failed() {
    let b = Shelf::new();
    b.prepare(&step(&b.v1, &b.v2), &b.v2);
    b.installed_and_failed(&b.v2);
    assert_eq!(b.install(), End::Restart);
    b.normal(&b.v1, "rolled-back");
    b.only(&b.v1.programs); // "new" went too, whose folder the old list does not have
}

#[test]
fn a_removed_program_stays_away() {
    let b = Shelf::new();
    b.take(&b.v1.programs[0]); // does not change
    b.take(&b.v1.programs[3]); // changes
    b.prepare(&whole(&b.v2), &b.v2);
    b.kept(&b.v2);
    let others =
        b.v2.programs
            .iter()
            .filter(|p| !["ppsspp", "scummvm"].contains(&p.id));
    assert_eq!(b.d.program_files(), files(others));
}

#[test]
fn an_empty_drive_gets_only_what_is_new() {
    let b = Shelf::new();
    b.v1.programs.iter().for_each(|p| b.take(p));
    b.prepare(&whole(&b.v2), &b.v2);
    assert_eq!(b.d.program_files(), files(&b.v2.programs[4..]));
    b.kept(&b.v2);
}

#[test]
fn a_damaged_program_is_repaired_by_a_whole_file_and_does_not_stop_a_step() {
    let b = Shelf::new();
    let path = b.d.program(&b.v1.programs[0]);
    put(&path, "short");
    b.prepare(&step(&b.v1, &b.v2), &b.v2); // the step does not have it
    assert_eq!(read(&path), b"short");
    b.has(&b.v2.programs[1..]);
    b.prepare(&whole(&b.v2), &b.v2);
    b.has(&b.v2.programs);
    b.kept(&b.v2);
}

#[test]
fn several_releases_at_once() {
    let b = Shelf::new();
    b.d.file(&step(&b.v1, &b.v2), &b.v2, "a");
    let last = step(&b.v2, &b.v3);
    assert_eq!(last.programs.len(), 1); // the core and "new" are in the first step alone
    b.d.apply(&b.d.file(&last, &b.v3, "b")).unwrap();
    assert!(!b.d.has_program(&b.v2.programs[3])); // one that was replaced on the way is not copied
    b.kept(&b.v3);
    b.only(&b.v3.programs);
}

#[test]
fn what_is_there_is_not_copied_again() {
    let b = Shelf::new();
    let file = b.d.file(&step(&b.v1, &b.v2), &b.v2, "u");
    b.d.apply(&file).unwrap();
    let opt = shown(&b.d.opt());
    let hook = Hook::new(move |path, _, _| assert!(!path.starts_with(&opt), "{path}"));
    watch::with(hook, || b.d.apply(&file)).unwrap();
    // Another update instead of the one that waits: the files only that one has go.
    b.d.apply(&b.d.file(&whole(&b.v3), &b.v3, "u")).unwrap();
    assert!(!b.d.has_program(&b.v2.programs[3]));
    b.has(&b.v3.programs);
    b.has(&b.v1.programs);
}

#[test]
fn a_program_that_is_not_what_the_list_names() {
    let b = Shelf::new();
    let check = |file: &Path| updater::check(&b.d.options(), bytes(file));
    let good = step(&b.v1, &b.v2);
    let mut bad = good.clone();
    bad.programs[1].1[2000] ^= 1;
    let file = b.d.file(&bad, &b.v2, "u");
    assert_eq!(reason(check(&file)), "damaged");
    assert_eq!(reason(b.d.apply(&file)), "damaged");
    assert!(boot_next(&b.d.table()).is_none());
    assert_eq!(b.d.program_files(), files(&b.v1.programs)); // the ones before it went again
    b.normal(&b.v1, "none");

    let mut bad = whole(&b.v2);
    bad.programs.pop();
    assert_eq!(reason(check(&b.d.file(&bad, &b.v2, "u"))), "damaged");
    let mut bad = good.clone();
    bad.list = bad.list.replace("\"format\": 1", "\"format\": 2");
    assert_eq!(reason(b.d.apply(&b.d.file(&bad, &b.v2, "u"))), "format");
    let (mut archive, list) = (good.archive(&b.v2), b.v2.list());
    let at = archive
        .windows(list.len())
        .position(|w| w == list.as_bytes())
        .unwrap();
    archive[at + 40] ^= 1;
    put(&file, archive);
    b.refused(&file, "damaged");
}

#[test]
fn a_full_drive() {
    let b = Shelf::new();
    let file = b.d.file(&whole(&b.v2), &b.v2, "u");
    let with = |free: u64| match watch::with(Rc::new(Free(free)), || b.d.apply(&file)) {
        Ok(done) => done.what.into(),
        Err(failed) => String::from_utf8(failed.reason).unwrap(),
    };
    let said = with(DRIVE_SPARE + 100);
    assert!(said.starts_with("space:18:"), "{said}");
    assert_eq!(b.d.program_files(), files(&b.v1.programs));
    assert!(!b.d.there(NEW));
    // What the programs take decides too, in whole clusters: room for the system's two files alone is not enough.
    let cluster = fs::metadata(&b.d.games).unwrap().blksize();
    let programs: u64 = [1, 3, 4]
        .map(|n| (b.v2.programs[n].data.len() as u64).next_multiple_of(cluster))
        .iter()
        .sum();
    let need = 4096 + b.v2.root.len() as u64 + DRIVE_SPARE + programs;
    let backup = b.v1.root.len() as u64;
    assert!(with(need - 1).starts_with("space:"));
    assert_eq!(with(need), "nobackup");
    assert_eq!(with(need + backup - 1), "nobackup");
    assert_eq!(with(need + backup), "ready");
}

/// Something else fills the drive while the programs are copied.
#[test]
fn the_drive_fills_up_meanwhile() {
    struct Full(Cell<bool>);
    impl Watch for Full {
        fn before_write(
            &self,
            path: &str,
            file: &fs::File,
            at: u64,
            data: &[u8],
        ) -> Result<(), String> {
            if !self.0.get() && !path.contains("/scummvm-") {
                return Ok(());
            }
            self.0.set(true);
            file.write_all_at(&data[..100], at).unwrap();
            Err("No space left on device".into())
        }
    }
    let b = Shelf::new();
    let file = b.d.file(&step(&b.v1, &b.v2), &b.v2, "u");
    let full = Rc::new(Full(false.into()));
    let done = watch::with(full.clone(), || b.d.apply(&file));
    assert!(full.0.get());
    assert_eq!(reason(done), "io");
    b.only(&b.v1.programs);
    b.normal(&b.v1, "none");
}

#[test]
fn what_the_player_put_there_is_left_alone() {
    let b = Shelf::new();
    let mine = [
        "notes.txt",
        "ppsspp/ppsspp.img",
        "ppsspp/ppsspp-0123456789ab.img.bak",
        "ppsspp/ppsspp-0123456789AB.img",
        "ppsspp/ppsspp-0123456789a.img",
        "mine/ppsspp-0123456789ab.img",
        "ppsspp-0123456789ab.img",
        "ppsspp/.nomedia",
    ];
    let left_over = [
        "ppsspp/ppsspp-0123456789ab.img",
        "ppsspp/ppsspp-0123456789ab.img.part",
        "retroarch/cores/core-other-0123456789ab.img",
        &format!("{}.part", b.v1.programs[0].path()),
    ];
    for name in mine.iter().chain(&left_over) {
        put(&b.d.opt().join(name), "x");
    }
    assert_eq!(what(b.d.settle()), "none");
    let mut want = files(&b.v1.programs);
    want.extend(mine.map(String::from));
    assert_eq!(b.d.program_files(), want);
}

#[test]
fn without_a_list_nothing_is_touched() {
    let b = Shelf::new();
    put(&b.d.opt().join("ppsspp/ppsspp-0123456789ab.img"), "x");
    let before = b.d.program_files();
    b.d.running_list(&b.v1.clone().with(vec![]));
    assert_eq!(what(b.d.settle()), "none");
    b.d.put(&list::LIST[1..], "{\"format\": 2, \"programs\": []}");
    assert_eq!(what(b.d.settle()), "none");
    assert_eq!(b.d.program_files(), before);
}

#[test]
fn a_folder_that_is_a_link() {
    let b = Shelf::new();
    let (elsewhere, folder) = (b.d.dir.join("elsewhere"), b.d.opt().join("scummvm"));
    let victim = elsewhere.join("scummvm-0123456789ab.img");
    put(&victim, "x");
    fs::remove_dir_all(&folder).unwrap();
    symlink(&elsewhere, &folder).unwrap();
    assert_eq!(what(b.d.settle()), "none");
    let step = b.d.file(&step(&b.v2, &b.v3), &b.v3, "step");
    assert_eq!(b.get(&step, "*"), "version");
    let whole = b.d.file(&whole(&b.v1), &b.v1, "whole");
    assert_eq!(b.get(&whole, "*"), "io");
    assert_eq!(read(&victim), b"x");
    assert_eq!(fs::read_dir(&elsewhere).unwrap().count(), 1);
}

#[test]
fn the_drive_is_not_there_when_the_update_is_kept() {
    let b = Shelf::new();
    b.prepare(&step(&b.v1, &b.v2), &b.v2);
    assert_eq!(b.install(), End::Restart);
    b.trial(&b.v2);
    b.d.running_list(&b.v2);
    b.d.mount_games(false);
    assert!(b.d.commit().unwrap().files_left);
    b.d.mount_games(true);
    b.has(&b.v1.programs);
    assert!(!b.d.settle().unwrap().files_left);
    b.only(&b.v2.programs);
}

/// The start system's last way out takes a whole file that has programs in it.
#[test]
fn the_last_way_out_reads_past_them() {
    let b = Shelf::new();
    b.prepare(&step(&b.v1, &b.v2), &b.v2);
    assert_eq!(b.install(), End::Restart);
    fs::remove_file(b.d.left(BACKUP)).unwrap();
    b.three_trials(&b.v2);
    b.installed_and_failed(&b.v2);
    b.d.file(&whole(&b.v1), &b.v1, "whole");
    assert_eq!(b.install(), End::Restart);
    b.normal(&b.v1, "rolled-back");
    b.only(&b.v1.programs);
}

#[test]
fn get_back() {
    let b = Shelf::new();
    let file = b.d.file(&whole(&b.v1), &b.v1, "u");
    assert_eq!(b.get(&file, "*"), "done"); // nothing is missing
    b.v1.programs.iter().for_each(|p| b.take(p));
    let said = RefCell::new(vec![]);
    let o = Options {
        progress: Box::new(|state: &str, percent: u32| {
            said.borrow_mut().push(format!("{state}:{percent}"));
        }),
        ..b.d.options()
    };
    assert_eq!(what(get_programs(&o, bytes(&file), b"retroarch")), "done");
    drop(o);
    let said = said.into_inner();
    assert_eq!(said[0], "copying:0");
    assert!(said.len() > 2);
    assert_eq!(b.d.program_files(), files(&b.v1.programs[1..3]));
    let v3 = b.d.file(&whole(&b.v3), &b.v3, "v3");
    assert_eq!(b.get(&v3, "scummvm"), "version");
    assert_eq!(b.get(&v3, "ppsspp"), "done"); // the same file in another version's update
    assert_eq!(b.get(&file, "*"), "done");
    b.has(&b.v1.programs);
    assert!(b.d.clean());

    // A damaged one, and another version's beside it.
    put(&b.d.program(&b.v1.programs[3]), "short");
    put(&b.d.program(&b.v2.programs[3]), &b.v2.programs[3].data);
    assert_eq!(b.get(&file, "scummvm"), "done");
    b.only(&b.v1.programs);

    // One of the right size in which a launch found a bad block.
    let mut bad = b.v1.programs[0].data.clone();
    bad[2500] ^= 1;
    put(&b.d.program(&b.v1.programs[0]), bad);
    assert_eq!(b.get(&file, "*"), "done");
    b.has(&b.v1.programs);
}

/// What the file has is copied, and it is not said that all is there.
#[test]
fn get_back_from_a_file_that_has_only_some() {
    let b = Shelf::new();
    b.v1.programs.iter().for_each(|p| b.take(p));
    let v3 = b.d.file(&whole(&b.v3), &b.v3, "u");
    assert_eq!(b.get(&v3, "*"), "version");
    assert!(b.d.has_program(&b.v1.programs[0]));
    assert!(!b.d.has_program(&b.v1.programs[3]));
    let own = b.d.file(&whole(&b.v1), &b.v1, "whole");
    assert_eq!(b.get(&own, "*"), "done");
    b.has(&b.v1.programs);
}

#[test]
fn get_back_while_an_update_waits() {
    let b = Shelf::new();
    b.prepare(&step(&b.v1, &b.v2), &b.v2);
    b.take(&b.v1.programs[3]);
    let own = b.d.file(&whole(&b.v1), &b.v1, "whole");
    assert_eq!(b.get(&own, "scummvm"), "done");
    b.has(&b.v1.programs);
    b.has(&b.v2.programs); // the other version's are the waiting update's
}

#[test]
fn what_get_back_refuses() {
    let b = Shelf::new();
    let d = &b.d;
    let good = whole(&b.v1);
    let file = d.file(&good, &b.v1, "u");
    b.take(&b.v1.programs[3]);
    let before = d.program_files();
    assert_eq!(b.get(&d.games.join("none.update.tar"), "*"), "nofile");
    let text = d.games.join("text.update.tar");
    put(&text, "hello");
    assert_eq!(b.get(&text, "*"), "damaged");
    let with = |change: fn(&mut Contents)| {
        let mut contents = good.clone();
        change(&mut contents);
        b.get(&d.file(&contents, &b.v1, "changed"), "*")
    };
    assert_eq!(with(|c| c.device = OTHER_DEVICE), "device");
    assert_eq!(with(|c| c.kind = "both"), "format");
    assert_eq!(with(|c| c.programs[3].1[7] ^= 1), "damaged");
    let v2 = d.file(&whole(&b.v2), &b.v2, "v2");
    assert_eq!(b.get(&v2, "scummvm"), "version");
    let said = watch::with(Rc::new(Free(1000)), || b.get(&file, "*"));
    assert!(said.starts_with("space:17:17"), "{said}");
    d.mount_games(false);
    assert_eq!(b.get(&file, "*"), "nodrive");
    d.mount_games(true);
    let other = d.card();
    assert!(other.lock());
    assert_eq!(b.get(&file, "*"), "busy");
    drop(other);
    let lock = d.dir.join("run/thimsy/boot/firstboot.lock");
    fs::create_dir_all(&lock).unwrap();
    assert_eq!(b.get(&file, "*"), "busy");
    fs::remove_dir(&lock).unwrap();
    assert_eq!(d.program_files(), before);
    assert_eq!(b.get(&file, "*"), "done");
}
