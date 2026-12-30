// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The power is cut everywhere. Each scenario installs an update on a device (tests.rs) with the real apply, start system,
//! commit and settle and boot.cmd's rule between them; the cut comes at every write and every flush of it in turn, in the
//! loader's writes too. What was written and not flushed is then partly there and partly not, sector by sector, and one
//! sector of a write is neither. The device is switched on again until it stands still, and every start on the way is judged
//! from the card's bytes: a system that is started is whole and has its own kernel, and at the end one of the two versions
//! runs with nothing of the update left. A second part cuts it twice, at every place and then soon after the next start
//! began, which is where a copy that is written in the wrong order would be the last good one; a third cuts it again and
//! again at random. The last ones cut the second of two updates, one that is chosen again after a cut, and one whose files a
//! person changes between the starts. Where the versions have programs on the games drive, every system that is started finds
//! its own there, and at the end no others are left.
//!
//! Whatever is cut, no write may leave the update's own places on the card: the two sectors of the record, the two partition
//! tables, the pair of boot halves and the system. The settings and the games are not among them.
//!
//! Every combination takes minutes, so without THIMSY_POWERCUT_ALL=1 the places are all tried but not all the ways to lose
//! what was not flushed, and of two cuts in a row every fourth pair.

use std::cell::{Cell, RefCell};
use std::collections::BTreeMap;
use std::os::unix::fs::FileExt;
use std::rc::Rc;
use std::sync::Mutex;

use super::watch::{Watch, power_off, until_off};
use super::*;

/// splitmix64: every run is the same one.
struct Random(Cell<u64>);

impl Random {
    fn new(seed: u32) -> Self {
        Self(Cell::new(seed.into()))
    }

    /// Below `end`.
    fn below(&self, end: usize) -> usize {
        self.0.update(|x| x.wrapping_add(0x9e37_79b9_7f4a_7c15));
        let mut x = self.0.get();
        x = (x ^ (x >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
        x = (x ^ (x >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
        ((x ^ (x >> 31)) % end as u64) as usize
    }

    fn one_in(&self, n: usize) -> bool {
        self.below(n) == 0
    }
}

/// What a write replaced.
struct Undo {
    at: u64,
    length: usize,
    old: Vec<u8>,
}

/// What was done since the last flush.
#[derive(Default)]
struct Unflushed {
    written: BTreeMap<String, Vec<Undo>>,
    removed: BTreeMap<String, Vec<u8>>,
    /// The new name, and the old one.
    renamed: BTreeMap<String, String>,
}

/// Cuts the power, and undoes then what was not flushed.
struct Cutter {
    card: String,
    random: Random,
    events: Cell<usize>,
    /// The event at which the power goes. 0: never.
    cut_at: Cell<usize>,
    unflushed: RefCell<Unflushed>,
}

fn is_under(path: &str, folder: &str) -> bool {
    path.strip_prefix(folder)
        .is_some_and(|rest| rest.is_empty() || rest.starts_with('/'))
}

impl Watch for Cutter {
    fn before_write(
        &self,
        path: &str,
        file: &fs::File,
        at: u64,
        data: &[u8],
    ) -> Result<(), String> {
        let end = at + data.len() as u64;
        let places = [
            (SECTOR, 34 * SECTOR),
            (OFFSET_A, OFFSET_A + SECTOR),
            (OFFSET_B, OFFSET_B + SECTOR),
            (HALF_A * MIB, (ROOT_MIB + 1) * MIB),
            (DISK_MIB * MIB - 33 * SECTOR, DISK_MIB * MIB),
        ];
        let inside = places.iter().any(|place| at >= place.0 && end <= place.1);
        assert!(inside || path != self.card, "a write from {at} to {end}");
        self.event();
        let size = file.metadata().unwrap().len();
        let mut old = vec![0; data.len().min(size.saturating_sub(at) as usize)];
        file.read_exact_at(&mut old, at).unwrap();
        let undo = Undo {
            at,
            length: data.len(),
            old,
        };
        let mut unflushed = self.unflushed.borrow_mut();
        unflushed.written.entry(path.into()).or_default().push(undo);
        Ok(())
    }

    fn flushed(&self, path: &str) {
        self.event();
        let mut unflushed = self.unflushed.borrow_mut();
        unflushed.written.retain(|file, _| !is_under(file, path));
        unflushed.removed.retain(|file, _| !is_under(file, path));
        // The flush of a file alone does not keep its name.
        unflushed
            .renamed
            .retain(|file, _| !is_under(file, path) || file == path);
    }

    fn before_remove(&self, path: &str) {
        self.event();
        let mut unflushed = self.unflushed.borrow_mut();
        unflushed.removed.insert(path.into(), read(Path::new(path)));
        unflushed.written.remove(path);
    }

    fn before_rename(&self, from: &str, to: &str) {
        self.event();
        let mut unflushed = self.unflushed.borrow_mut();
        let flushed = !unflushed.written.contains_key(from);
        assert!(flushed, "{from} gets its name before it is on the card");
        unflushed.renamed.insert(to.into(), from.into());
    }
}

impl Cutter {
    fn event(&self) {
        self.events.update(|n| n + 1);
        if self.events == self.cut_at {
            power_off();
        }
    }

    /// A step of the device. None when the power went in it, and what was not flushed is lost.
    fn run<T>(self: &Rc<Self>, step: impl FnOnce() -> T) -> Option<T> {
        let done = until_off(|| watch::with(self.clone(), step));
        if done.is_none() {
            self.lose();
        }
        done
    }

    fn cut_in(&self, events: usize) {
        self.cut_at.set(self.events.get() + events);
    }

    fn lose(&self) {
        let Unflushed {
            written,
            removed,
            renamed,
        } = self.unflushed.take();
        let random = &self.random;
        for (to, from) in renamed {
            if random.one_in(2) && Path::new(&to).exists() {
                fs::rename(to, from).unwrap();
            }
        }
        for (path, data) in removed {
            if random.one_in(2) && !Path::new(&path).exists() {
                fs::write(path, data).unwrap();
            }
        }
        for (path, undos) in written {
            let file = fs::File::options().read(true).write(true).open(&path);
            if path == self.card {
                self.undo(&file.unwrap(), &undos);
            } else if let Ok(file) = file {
                if random.one_in(4) {
                    fs::remove_file(&path).unwrap();
                } else if random.one_in(3) {
                    let size = file.metadata().unwrap().len() as usize;
                    file.set_len(random.below(size + 1) as u64).unwrap();
                } else {
                    self.undo(&file, &undos);
                }
            }
        }
        self.events.set(0);
        self.cut_at.set(0);
    }

    fn undo(&self, file: &fs::File, undos: &[Undo]) {
        for undo in undos.iter().rev() {
            for (i, sector) in undo.old.chunks(512).enumerate() {
                if self.random.one_in(2) {
                    file.write_all_at(sector, undo.at + i as u64 * 512).unwrap();
                }
            }
        }
        for undo in undos {
            let sector = self.random.below(undo.length.div_ceil(512)) as u64;
            if !self.random.one_in(4) {
                let junk = pattern(512, self.random.below(1 << 32) as u32);
                file.write_all_at(&junk, undo.at + sector * 512).unwrap();
            }
        }
    }
}

#[derive(Clone, Copy)]
struct Scenario {
    name: &'static str,
    /// A step file, else a whole one.
    step: bool,
    backup: bool,
    /// The new system reaches the menu.
    works: bool,
    /// Both have programs on the games drive.
    programs: bool,
}

const fn scenario(name: &'static str, [step, backup, works, programs]: [bool; 4]) -> Scenario {
    Scenario {
        name,
        step,
        backup,
        works,
        programs,
    }
}

const SCENARIOS: [Scenario; 8] = [
    scenario("a step that works", [true, true, true, false]),
    scenario("a step that does not start", [true, true, false, false]),
    scenario("a whole file that works", [false, true, true, false]),
    scenario(
        "a whole file that does not start",
        [false, true, false, false],
    ),
    scenario(
        "a whole file without a way back",
        [false, false, true, false],
    ),
    scenario("a step with programs that works", [true, true, true, true]),
    scenario(
        "a step with programs that does not start",
        [true, true, false, true],
    ),
    scenario(
        "a whole file with programs without a way back",
        [false, false, true, true],
    ),
];

/// One update with the power cut in it.
struct Run {
    scenario: Scenario,
    /// The event of the first cut. 0: none.
    at: usize,
    seed: u32,
    /// The events of the first and of the second start after it at which it is cut again. 0: not at all.
    then: [usize; 2],
    /// How often it is cut again at random.
    again: usize,
    /// Installed first; the old version is the update of it.
    before: bool,
    /// How often the update is chosen again after a cut.
    applies: usize,
    /// How often the update's files are changed between two starts.
    changes: usize,
}

impl Run {
    fn new(scenario: Scenario, at: usize, seed: usize) -> Self {
        Self {
            scenario,
            at,
            seed: seed as u32,
            then: [0; 2],
            again: 0,
            before: false,
            applies: 0,
            changes: 0,
        }
    }
}

struct Trouble {
    d: Device,
    cut: Rc<Cutter>,
    /// The old and the new version.
    versions: [Version; 2],
    file: PathBuf,
    result: &'static str,
    run: Run,
}

/// The versions, made once.
struct Versions {
    before: Version,
    plain: [Version; 2],
    with_programs: [Version; 2],
}

impl Versions {
    /// One program that stays, one that changes, one removed by the player, and one that only one of them has.
    fn new() -> Self {
        let plain = [Version::new("0.1.0", 1, 40), Version::new("0.2.0", 2, 44)];
        let programs = |core, gone, last| {
            let core = Prog::new("core-one", core, core as u32).core();
            let gone = Prog::new("gone", gone, gone as u32);
            vec![Prog::new("stays", 5000, 50), core, gone, last]
        };
        let old = programs(9000, 700, Prog::new("dropped", 3000, 53));
        let new = programs(8000, 800, Prog::new("added", 2000, 63));
        Self {
            before: Version::new("0.0.9", 9, 42),
            with_programs: [plain[0].clone().with(old), plain[1].clone().with(new)],
            plain,
        }
    }
}

/// What came of a run: the version that is there at the end, and what was said of the update; None: the whole of it has
/// fewer events than `at`.
struct Came {
    new: bool,
    result: &'static str,
    events: usize,
}

impl Trouble {
    fn new(v: &Versions, run: Run) -> Self {
        let s = run.scenario;
        let versions = if s.programs {
            &v.with_programs
        } else {
            &v.plain
        }
        .clone();
        let [old, new] = &versions;
        let mut d = Device::new(if run.before { &v.before } else { old });
        for p in old.programs.iter().filter(|p| p.id == "gone") {
            fs::remove_file(d.program(p)).unwrap();
        }
        if run.before {
            // An update that nothing cuts, so that this one goes back into the first half.
            d.apply(&d.file(&step(&v.before, old), old, "first"))
                .unwrap();
            assert_eq!((d.loader(), d.start()), (Boot::Start, End::Restart));
            assert_eq!(d.loader(), Boot::Trial);
            d.booted(Boot::Trial);
            d.commit().unwrap();
            d.version.set(old.name);
            d.booted(Boot::Normal);
        }
        let update = if s.step { step(old, new) } else { whole(new) };
        let file = d.file(&update, new, "u");
        if run.changes > 0 {
            d.file(&whole(old), old, "whole-old");
            d.file(&whole(new), new, "whole-new");
        }
        d.without_backup = !s.backup;
        let cut = Cutter {
            card: super::updates::shown(&d.disk),
            random: Random::new(run.seed),
            events: 0.into(),
            cut_at: run.at.into(),
            unflushed: Default::default(),
        };
        Self {
            d,
            cut: cut.into(),
            versions,
            file,
            result: "none",
            run,
        }
    }

    /// The files a version has on the drive: the player had removed "gone" before the update.
    fn programs_of(&self, version: usize) -> BTreeSet<String> {
        let all = self.versions[version].programs.iter();
        all.filter(|p| p.id != "gone").map(Prog::path).collect()
    }

    fn loaded(&self) -> Boot {
        let kind = self.d.loader();
        self.d.booted(kind);
        kind
    }

    fn running(&self, kind: Boot) -> usize {
        let [old, new] = &self.versions;
        let which = self.d.runs(kind, &[old, new]);
        which.unwrap_or_else(|| panic!("a start with no whole system: {kind:?}"))
    }

    /// The preparation, the restart, and all that follows until the first cut. None when it came; else whether that was
    /// all of it.
    fn first_part(&self) -> Option<()> {
        self.d.apply(&self.file).unwrap();
        for _ in 0..12 {
            if self.run.at == 0 {
                break;
            }
            match self.loaded() {
                Boot::Start => assert_eq!(self.d.start(), End::Restart),
                Boot::Trial => {
                    self.d.running_list(&self.versions[1]);
                    if self.run.scenario.works {
                        self.d.commit().unwrap();
                    }
                }
                Boot::Normal => {
                    let v = self.running(Boot::Normal);
                    self.d.running_list(&self.versions[v]);
                    self.d.settle().unwrap();
                    break;
                }
            }
        }
        Some(())
    }

    /// One start. The version that is there when it is all over.
    fn start(&mut self) -> Option<usize> {
        let random = &self.cut.random;
        let kind = self.loaded();
        self.d.mount_games(true);
        if kind == Boot::Start {
            if self.run.changes > 0 && random.one_in(2) {
                self.run.changes -= 1;
                self.change_a_file();
            }
            assert_eq!(self.d.start(), End::Restart, "the start system gave up");
            return None;
        }
        let v = self.running(kind);
        let version = &self.versions[v];
        self.d.running_list(version);
        for p in &version.programs {
            let has = self.d.has_program(p);
            assert_eq!(has, p.id != "gone", "{} and {}", version.name, p.id);
        }
        if kind == Boot::Trial {
            assert_eq!(v, 1, "a trial of the old system");
            if self.run.scenario.works {
                self.d.commit().unwrap();
            }
            return None;
        }
        self.d.version.set(version.name);
        // The games drive is there when the menu shows, or a moment later, or not in this start at all.
        let drive = random.below(3);
        self.d.mount_games(drive == 0);
        let done = self.d.settle().unwrap();
        if done.what != "none" {
            self.result = done.what;
        }
        self.d.mount_games(true);
        if done.files_left {
            assert_ne!(drive, 0);
            if drive == 2 {
                return None;
            }
            self.d.settle().unwrap();
        }
        if v == 0 && self.run.applies > 0 {
            // Chosen again, and cut again.
            self.run.applies -= 1;
            self.result = "none";
            self.cut.cut_in(1 + random.below(90));
            self.d.apply(&self.file).unwrap();
            return None;
        }
        assert!(self.d.clean(), "something of the update is left");
        assert_eq!(self.d.program_files(), self.programs_of(v));
        Some(v)
    }

    /// What a person or a game does to the two files; both versions' whole files lie on the drive.
    fn change_a_file(&self) {
        let random = &self.cut.random;
        let path = self.d.left(if random.one_in(2) { BACKUP } else { NEW });
        let mut data = read(&path);
        if data.is_empty() || random.one_in(2) {
            let _ = fs::remove_file(path);
        } else {
            let at = random.below(data.len());
            data[at] ^= 1;
            put(&path, data);
        }
    }

    fn go(mut self) -> Option<Came> {
        let cut = self.cut.clone();
        let whole = cut.run(|| self.first_part()).is_some();
        if whole && self.run.at > 0 {
            return None;
        }
        for start in 0..60 {
            if self.run.again > 0 && !cut.random.one_in(3) {
                self.run.again -= 1;
                let within = if cut.random.one_in(2) { 60 } else { 14 };
                cut.cut_in(1 + cut.random.below(within));
            } else {
                cut.cut_at
                    .set(self.run.then.get(start).copied().unwrap_or(0));
            }
            if let Some(Some(v)) = cut.run(|| self.start()) {
                // An update that works, was prepared and had its files is installed; one that does not start is not.
                let works = self.run.scenario.works;
                assert!(works || v == 0);
                assert!(self.run.at > 0 || !works || v == 1);
                return Some(Came {
                    new: v == 1,
                    result: self.result,
                    events: cut.events.get(),
                });
            }
        }
        panic!("it never stands still");
    }
}

/// Runs them all on a few threads. One that fails is named.
fn all<T: Send>(
    runs: impl IntoIterator<Item = Run> + Send,
    each: impl Fn(&str, Option<Came>) -> T + Sync,
) {
    let versions = &Versions::new();
    let left = &Mutex::new(runs.into_iter().collect::<Vec<_>>().into_iter());
    let each = &each;
    std::thread::scope(|scope| {
        for _ in 0..std::thread::available_parallelism().map_or(1, usize::from) {
            scope.spawn(move || {
                struct Named(String);
                impl Drop for Named {
                    fn drop(&mut self) {
                        if std::thread::panicking() {
                            eprintln!("in {}", self.0);
                        }
                    }
                }
                loop {
                    let Some(run) = left.lock().unwrap().next() else {
                        break;
                    };
                    let name = run.scenario.name;
                    let (at, then, again, seed) = (run.at, run.then, run.again, run.seed);
                    let named = format!(
                        "{name}, cut at {at}, then {then:?}, then {again} times, seed {seed}"
                    );
                    let _named = Named(named);
                    each(name, Trouble::new(versions, run).go());
                }
            });
        }
    });
}

fn everything() -> bool {
    std::env::var_os("THIMSY_POWERCUT_ALL").is_some()
}

/// More with THIMSY_POWERCUT_ALL.
fn times(few: usize, many: usize) -> usize {
    if everything() { many } else { few }
}

/// `count` runs of the scenarios in turn, each cut first at one of its events.
fn at_random(count: usize, seed: u32, again: usize) -> Vec<Run> {
    let random = Random::new(seed);
    let one = |i: usize| {
        let s = SCENARIOS[i % SCENARIOS.len()];
        let events = if s.programs { 130 } else { 90 };
        Run {
            again,
            ..Run::new(s, 1 + random.below(events), random.below(1 << 32))
        }
    };
    (0..count).map(one).collect()
}

#[test]
fn without_one_every_scenario_ends_as_it_should() {
    all(SCENARIOS.map(|s| Run::new(s, 0, 1)), |name, came| {
        let came = came.unwrap();
        let s = SCENARIOS.iter().find(|s| s.name == name).unwrap();
        let want = if s.works {
            (true, "none")
        } else {
            (false, "rolled-back")
        };
        assert_eq!((came.new, came.result), want);
        assert!(came.events > 0);
    });
}

#[test]
fn at_every_write_and_every_flush() {
    // More places than any has.
    const MOST: usize = 260;
    let runs = SCENARIOS.iter().flat_map(|s| {
        let seeds = 1..=times(1, 3);
        let places = (1..=MOST).flat_map(move |at| seeds.clone().map(move |seed| (at, seed)));
        places.map(|(at, seed)| Run::new(*s, at, seed * 7919 + at))
    });
    let ends = Mutex::new(BTreeMap::new());
    all(runs.collect::<Vec<_>>(), |name, came| {
        let end = match came {
            Some(came) => format!("{} {}", if came.new { "new" } else { "old" }, came.result),
            None => String::new(),
        };
        *ends
            .lock()
            .unwrap()
            .entry((name.to_owned(), end))
            .or_insert(0) += 1;
    });
    let ends = ends.into_inner().unwrap();
    for s in SCENARIOS {
        let of = |none: bool| {
            let ends = ends
                .iter()
                .filter(move |(key, _)| key.0 == s.name && key.1.is_empty() == none);
            ends.map(|(key, n)| (&key.1, *n)).collect::<Vec<_>>()
        };
        let cuts: usize = of(false).iter().map(|end| end.1).sum();
        println!("{}: {cuts} cuts; {:?}", s.name, of(false));
        assert!(cuts > 40, "{}", s.name);
        assert!(!of(true).is_empty(), "{} has more places", s.name);
    }
}

#[test]
fn twice_in_a_row() {
    let pairs = (1..=100).flat_map(|at| (1..=12).map(move |then| (at, then)));
    let few = pairs.filter(|(at, then)| everything() || (at + then) % 4 == 0);
    let runs = few.flat_map(|(at, then)| {
        [0, 1].map(|s| Run {
            then: [then, 0],
            ..Run::new(SCENARIOS[s], at, at * 100 + then)
        })
    });
    all(runs.collect::<Vec<_>>(), |_, _| {});
}

/// The one way to lose both copies of the record while the system is half written, were they written in a fixed order: a cut
/// in the system, one in the record's second copy, and one in its first.
#[test]
fn three_in_a_row_while_the_record_is_saved() {
    let mut runs = vec![];
    for s in &SCENARIOS[..times(1, 2)] {
        for at in (1..=100).step_by(2) {
            for save in 0..16 {
                runs.push(Run {
                    then: [1 + save / 4, 1 + save % 4],
                    ..Run::new(*s, at, at * 100 + save + 1)
                });
            }
        }
    }
    all(runs, |_, _| {});
}

#[test]
fn again_and_again_at_random() {
    all(at_random(times(250, 1000), 2026, 6), |_, _| {});
}

/// The boot halves have changed places, and the record and table hold what the first update left.
#[test]
fn in_the_next_update() {
    let mut runs = vec![];
    for s in [0, 1, 3] {
        for at in (1..=100).filter(|at| everything() || at % 3 == 0) {
            runs.push(Run {
                again: at % 4,
                before: true,
                ..Run::new(SCENARIOS[s], at, at * 31)
            });
        }
    }
    all(runs, |_, _| {});
}

/// The player tries again at once, over whatever the cut one left.
#[test]
fn when_it_is_chosen_again_after_a_cut() {
    let runs = at_random(times(150, 600), 512, 3);
    all(
        runs.into_iter()
            .map(|run| Run { applies: 3, ..run })
            .collect::<Vec<_>>(),
        |_, _| {},
    );
}

/// The files are changed or deleted in the minutes in which the system may be half written, and the power goes too. With the
/// whole files on the drive every way ends in one of the two versions.
#[test]
fn while_the_player_changes_the_files() {
    let runs = at_random(times(200, 800), 810, 4);
    let changed = runs.into_iter().map(|run| Run {
        at: 30 + (run.at - 1) * 2 / 3,
        changes: 1 + run.seed as usize % 3,
        ..run
    });
    all(changed.collect::<Vec<_>>(), |_, _| {});
}
