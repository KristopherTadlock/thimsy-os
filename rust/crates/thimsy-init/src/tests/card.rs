// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A card for the first boot's tests: its table, what lies on it, the kernel's view of it, and the tools that work on
//! it. The power can go at any call of a tool and before any change that the program makes itself. What was not synced
//! by then is lost from any point on.

use std::collections::{BTreeMap, BTreeSet, HashSet};
use std::ffi::OsString;
use std::os::unix::fs::MetadataExt;
use std::panic::{AssertUnwindSafe, catch_unwind, resume_unwind};
use std::path::{Path, PathBuf};

use super::World;
use crate::first_boot::{Call, Settings, System, run};

pub const RESERVED: &str = "8da63339-0007-60c0-c436-083ac8230908";
pub const BASIC_DATA: &str = "ebd0a0a2-b9e5-4433-87c0-68b6b72699c7";
const LINUX: &str = "0fc63daf-8483-4772-8e79-3d69d8477de4";
const RANDOM: &str = "/proc/sys/kernel/random/uuid";
const DISK: &str = "mmcblk1";
const GAMES: &str = "mmcblk1p6";
const SEED: &str = "/run/thimsy/boot/firstboot.seed";
pub const INDEX: &str = "/storage/.config/thimsy/data/system/nano_scrape/index.json";
pub const MARKER: &str = "/storage/.config/.thimsy-packin-index.pending";

#[derive(Clone, Debug, PartialEq)]
pub struct Entry {
    pub start: i64,
    pub size: i64,
    pub kind: String,
    pub guid: String,
    pub name: String,
}

#[derive(Clone, Debug, PartialEq)]
pub enum Contents {
    ExFat {
        serial: u32,
        label: String,
        /// In its own sectors
        length: u64,
        /// The format was not cut
        whole: bool,
    },
    Ext4,
    Fat,
}

/// A filesystem and the files put on it.
pub type Drive = Option<(Contents, BTreeSet<String>)>;

/// A file under /storage/.config, or a folder: its bytes, and whether it is nano's.
type Tree = BTreeMap<String, (Option<Vec<u8>>, bool)>;

/// What the test wants to happen at one call.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Fault {
    None,
    /// The power goes before it; in the middle of it, when it is a format or a copy
    Cut(usize),
    Torn(usize),
    /// The tool does nothing, or its work, and says that it failed
    Fails(usize),
    FailsAfter(usize),
    /// "D60firstboot stop" comes before it
    Stop(usize),
}

/// The bundle that `Card::with_bundle` has, in MiB of the disk: a header and the archive.
pub const BUNDLE: i64 = 3000;
const ARCHIVE_MIB: i64 = 20;
/// The sums and names of the programs in it.
const PROGRAMS: [&str; 2] = [
    "aa11  ppsspp/ppsspp-1.img",
    "bb22  retroarch/cores/nes 2.img",
];

pub struct Card {
    pub world: World,
    pub settings: Settings,
    pub sector: i64,
    /// In sectors
    pub size: i64,
    pub last: i64,
    pub guid: String,
    pub entries: BTreeMap<u32, Entry>,
    /// Where games starts
    pub place: i64,
    pub drive: Drive,
    /// The start that the kernel has for partition 6
    pub kernel: Option<i64>,
    pub fault: Fault,
    /// Calls and changes in this run
    pub steps: usize,
    pub formats: u32,
    pub calls: Vec<String>,
    /// The tools that failed, in any run
    pub failed: BTreeSet<String>,
    /// How often umount is still refused
    pub busy: u32,
    /// The program that is wrong on the card after every copy of the bundle
    pub wrong: Option<&'static str>,
    /// The programs that were deleted
    pub deleted: Vec<String>,
    /// What the fault came to: a tool's call, or "" for a change that the program makes itself
    pub fault_at: String,
    /// How many calls came before the stop
    pub calls_before_stop: usize,
    has_bundle: bool,
    /// The MiB of the archive that tar has read
    tar: Option<i64>,
    guids: u32,
    pub mounted: bool,
    /// The states since the last sync, oldest first; the first is on the card
    drives: Vec<Drive>,
    trees: Vec<Tree>,
    nanos: HashSet<u64>,
    /// Which of them a cut leaves: the oldest is 0
    pub keep: (usize, usize),
}

fn guid(version: u32, number: u32) -> String {
    format!("{number:08x}-0000-{version}000-8000-00000000000{version}")
}

pub fn settings() -> Settings {
    Settings {
        games_name: "games".into(),
        games_label: "THIMSY".into(),
        games_min_mib: 64,
        info_name: "info".into(),
        seed_wait: 5,
    }
}

impl Card {
    /// A card as the image leaves it, 4 GiB large, in a device that has pack-in games.
    pub fn written(sector: i64, pinned: bool) -> Self {
        let mib = (1 << 20) / sector;
        let version = if pinned { 5 } else { 4 };
        let layout = [
            ("uboot", 8, 8, RESERVED),
            ("boot", 24, 40, RESERVED),
            ("root", 104, 512, LINUX),
            ("data", 616, 128, LINUX),
            ("info", 744, 64, BASIC_DATA),
        ];
        let entries = (1..)
            .zip(layout)
            .map(|(number, (name, start, size, kind))| {
                let entry = Entry {
                    start: start * mib,
                    size: size * mib,
                    kind: kind.into(),
                    guid: guid(version, number),
                    name: name.into(),
                };
                (number, entry)
            });
        let mut card = Self {
            world: World::new("card"),
            settings: settings(),
            sector,
            size: 4096 * mib,
            last: 809 * mib - 34,
            guid: guid(version, 0xd15c),
            entries: entries.collect(),
            place: 810 * mib,
            drive: None,
            kernel: None,
            fault: Fault::None,
            steps: 0,
            formats: 0,
            calls: Vec::new(),
            failed: BTreeSet::new(),
            busy: 0,
            wrong: None,
            deleted: Vec::new(),
            fault_at: String::new(),
            calls_before_stop: 0,
            has_bundle: false,
            tar: None,
            guids: 0,
            mounted: false,
            drives: Vec::new(),
            trees: Vec::new(),
            nanos: HashSet::new(),
            keep: (0, 0),
        };
        let packs = "/usr/share/thimsy/pack-ins";
        card.world
            .write(&format!("{packs}/ROMs/nes/New.nes"), "NEW");
        card.world.write(&format!("{packs}/ES-DE/list.xml"), "LIST");
        card.world.write(
            &format!("{packs}/nano-index.json"),
            "{\"items\": [\"@GAMES@/ROMs/nes/New.nes\"]}",
        );
        card.world.folder("/storage/.config/thimsy/data/system");
        card.world.write("/proc/cmdline", "root=/dev/mmcblk1p3\n");
        card.new_guid();
        card.boot();
        card
    }

    pub fn mib(&self) -> i64 {
        (1 << 20) / self.sector
    }

    pub fn without_pack_ins(self) -> Self {
        let packs = self.world.path("/usr/share/thimsy/pack-ins");
        std::fs::remove_dir_all(packs).unwrap();
        self
    }

    /// A system whose programs are files on the games drive, and the bundle that the image brings them in.
    pub fn with_bundle(mut self) -> Self {
        let share = |name: &str| format!("/usr/share/thimsy/{name}");
        for folder in ["ROMs", "ES-DE"] {
            let folder = self.world.path(&share(&format!("pack-ins/{folder}")));
            std::fs::remove_dir_all(folder).unwrap();
        }
        self.world.write(&share("programs.json"), "{}\n");
        let sums = PROGRAMS.join("\n") + "\n";
        self.world.write(&share("programs.sha256"), sums);
        self.has_bundle = true;
        self.set_layout("ab12", 300);
        self
    }

    /// What the system says of the bundle: its id, and how many MiB the copies take.
    pub fn set_layout(&self, id: &str, copies: i64) {
        let layout = format!(
            "layout=x-1\nbundle.start={}\nbundle.size={}\nbundle.copy={}\nbundle.id={id}\n",
            BUNDLE * 2048,
            (ARCHIVE_MIB + 1) << 20,
            copies << 20
        );
        self.world.write("/usr/share/thimsy/card-layout", layout);
    }

    /// Pack-in games that have no box art index.
    pub fn without_index(self) -> Self {
        let index = self
            .world
            .path("/usr/share/thimsy/pack-ins/nano-index.json");
        std::fs::remove_file(index).unwrap();
        self
    }

    /// A drive that was there before the image was written again.
    pub fn with_library(mut self, contents: Contents) -> Self {
        self.drive = Some((contents, BTreeSet::from(["a saved game".to_owned()])));
        self.boot();
        self
    }

    fn new_guid(&mut self) {
        self.guids += 1;
        self.world
            .write(RANDOM, guid(4, 0xffff_0000 | self.guids) + "\n");
    }

    /// The power comes back: /run is empty, and the kernel reads the whole table.
    pub fn boot(&mut self) {
        for folder in ["/run", "/sys", "/dev"] {
            let _ = std::fs::remove_dir_all(self.world.path(folder));
        }
        self.world.folder("/run/thimsy");
        let folder = format!("/sys/class/block/{DISK}");
        let blocks = self.sector / 512;
        self.world.write(
            &format!("{folder}/size"),
            format!("{}\n", self.size * blocks),
        );
        self.world.write(&format!("/dev/{DISK}"), "");
        self.kernel = None;
        for (number, entry) in self.entries.clone() {
            self.add_partition(number, entry.start);
        }
        self.set_mounted(false);
        self.tar = None;
        self.fault = Fault::None;
        self.steps = 0;
        self.calls.clear();
        self.drives = vec![self.drive.clone()];
        self.trees = vec![self.tree()];
    }

    fn set_mounted(&mut self, is_mounted: bool) {
        self.mounted = is_mounted;
        let seed = self.world.path(SEED);
        let line = format!("/dev/{GAMES} {} exfat rw 0 0\n", seed.display());
        let mounts = if is_mounted { &line } else { "" };
        self.world.write("/proc/mounts", mounts);
    }

    pub fn add_partition(&mut self, number: u32, start: i64) {
        let name = format!("{DISK}p{number}");
        let blocks = start * (self.sector / 512);
        for folder in [
            format!("/sys/class/block/{name}"),
            format!("/sys/class/block/{DISK}/{name}"),
        ] {
            self.world.write(&format!("{folder}/partition"), "");
            self.world
                .write(&format!("{folder}/start"), format!("{blocks}\n"));
        }
        self.world.write(&format!("/dev/{name}"), "");
        if number == 6 {
            self.kernel = Some(start);
        }
    }

    /// One run of the program, to its end or to the cut. None for a cut.
    pub fn run(&mut self) -> Option<bool> {
        let root = self.world.root();
        let settings = self.settings.clone();
        let done = catch_unwind(AssertUnwindSafe(|| run(&root, &settings, self)));
        match done {
            Ok(done) => {
                self.look();
                Some(done)
            }
            Err(what) if what.is::<Power>() => {
                self.drive = self.drives[self.keep.0].clone();
                let tree = self.trees[self.keep.1].clone();
                self.put_tree(&tree);
                None
            }
            Err(what) => resume_unwind(what),
        }
    }

    /// How many states of the drive and of /storage a cut could leave.
    pub fn states(&self) -> (usize, usize) {
        (self.drives.len(), self.trees.len())
    }

    fn tree(&self) -> Tree {
        let base = self.world.path("/storage/.config");
        let mut tree = Tree::new();
        let mut folders = vec![base.clone()];
        while let Some(folder) = folders.pop() {
            for entry in std::fs::read_dir(folder).unwrap() {
                let path = entry.unwrap().path();
                let about = path.symlink_metadata().unwrap();
                let bytes = if about.is_dir() {
                    folders.push(path.clone());
                    None
                } else {
                    Some(std::fs::read(&path).unwrap())
                };
                let name = path.strip_prefix(&base).unwrap().to_str().unwrap();
                tree.insert(name.into(), (bytes, self.nanos.contains(&about.ino())));
            }
        }
        tree
    }

    fn put_tree(&mut self, tree: &Tree) {
        let base = self.world.path("/storage/.config");
        std::fs::remove_dir_all(&base).unwrap();
        std::fs::create_dir(&base).unwrap();
        self.nanos.clear();
        for (name, (bytes, is_nanos)) in tree {
            let path = base.join(name);
            match bytes {
                Some(bytes) => std::fs::write(&path, bytes).unwrap(),
                None => {
                    use std::os::unix::fs::DirBuilderExt;
                    let folder = std::fs::DirBuilder::new().mode(0o700).create(&path);
                    folder.unwrap();
                }
            }
            if *is_nanos {
                self.nanos.insert(path.metadata().unwrap().ino());
            }
        }
    }

    pub fn is_nanos(&self, path: &str) -> bool {
        let about = self.world.path(path).symlink_metadata();
        self.nanos.contains(&about.unwrap().ino())
    }

    /// Notes what changed since the last step.
    fn look(&mut self) {
        if self.drives.last() != Some(&self.drive) {
            self.drives.push(self.drive.clone());
        }
        let tree = self.tree();
        if self.trees.last() != Some(&tree) {
            self.trees.push(tree);
        }
    }

    /// Every step begins here. True when this one is to fail before it does anything.
    fn step(&mut self) -> bool {
        self.look();
        self.check();
        self.steps += 1;
        if self.fault == Fault::Cut(self.steps) {
            resume_unwind(Box::new(Power));
        }
        if self.fault == Fault::Stop(self.steps) {
            self.world.write("/run/thimsy/boot/firstboot.stop", "");
            self.calls_before_stop = self.calls.len();
        }
        self.fault == Fault::Fails(self.steps)
    }

    fn is_at_fault(&self) -> bool {
        let (Fault::Cut(step)
        | Fault::Torn(step)
        | Fault::Fails(step)
        | Fault::FailsAfter(step)
        | Fault::Stop(step)) = self.fault
        else {
            return false;
        };
        step == self.steps
    }

    fn is_torn(&self) -> bool {
        self.fault == Fault::Torn(self.steps)
    }

    /// At no moment is there a basic-data entry without a whole filesystem, as the card is now or after a cut.
    fn check(&self) {
        let Some(games) = self.entries.get(&6) else {
            return;
        };
        if games.kind == BASIC_DATA && games.start == self.place {
            for drive in &self.drives {
                let whole = matches!(
                    drive,
                    Some((
                        Contents::Ext4 | Contents::Fat | Contents::ExFat { whole: true, .. },
                        _
                    ))
                );
                assert!(whole, "basic data without a filesystem: {drive:?}");
            }
        }
    }

    fn sfdisk(&mut self, args: &[&str], input: &str) -> Option<Vec<u8>> {
        if let ["--dump", _] = args {
            return Some(self.dump().into_bytes());
        }
        // It syncs the disk itself: what it writes stays.
        let ["--no-tell-kernel", args @ ..] = args else {
            panic!("the kernel would be told: {args:?}");
        };
        match args {
            ["--disk-id", _, new] => {
                self.guid = (*new).into();
                self.new_guid();
            }
            ["--part-uuid", _, number, new] => {
                self.entry(number).guid = (*new).into();
                self.new_guid();
            }
            ["--part-type", _, number, kind] => self.entry(number).kind = (*kind).into(),
            ["--relocate", "gpt-bak-std", _] => self.last = self.size - 34,
            ["--force", "-N", "6", _] => {
                assert!(!self.entries.contains_key(&6));
                let field = |key: &str| {
                    let mut fields = input.trim_end().split(',').map(str::trim);
                    let value = fields.find_map(|field| field.strip_prefix(key))?;
                    Some(value.trim_matches('"').to_owned())
                };
                let start: i64 = field("start=").unwrap().parse().unwrap();
                let whole = (self.last + 1) / self.mib() * self.mib();
                let size = field("size=").map_or(whole - start, |size| size.parse().unwrap());
                for (number, other) in &self.entries {
                    assert!(start >= other.start + other.size, "over entry {number}");
                }
                assert!(size > 0 && start + size <= self.last + 1);
                let entry = Entry {
                    start,
                    size,
                    kind: field("type=").unwrap(),
                    guid: guid(4, 0x6a3e5),
                    name: field("name=").unwrap(),
                };
                self.entries.insert(6, entry);
            }
            _ => panic!("sfdisk {args:?}"),
        }
        Some(Vec::new())
    }

    fn entry(&mut self, number: &str) -> &mut Entry {
        self.entries.get_mut(&number.parse().unwrap()).unwrap()
    }

    pub fn dump(&self) -> String {
        let mut out = format!(
            "label: gpt\nlabel-id: {}\ndevice: /dev/{DISK}\nunit: sectors\nfirst-lba: 34\nlast-lba: {}\nsector-size: {}\n\n",
            self.guid.to_uppercase(),
            self.last,
            self.sector
        );
        for (number, e) in &self.entries {
            out += &format!(
                "/dev/{DISK}p{number} : start={:>12}, size={:>12}, type={}, uuid={}, name=\"{}\"\n",
                e.start,
                e.size,
                e.kind.to_uppercase(),
                e.guid.to_uppercase(),
                e.name
            );
        }
        out
    }

    /// Bytes of the disk: zeros but for the start of the drive, and nothing past the disk's end.
    fn bytes(&self, at: i64, count: i64) -> Vec<u8> {
        let end = (self.size * self.sector).min(at + count);
        let mut out = vec![0; usize::try_from((end - at).max(0)).unwrap()];
        let start = self.place * self.sector;
        for (place, bytes) in self
            .drive
            .iter()
            .flat_map(|(contents, _)| start_of(contents))
        {
            let from = usize::try_from(start + place as i64 - at);
            if let Ok(from) = from
                && let Some(room) = out.get_mut(from..)
            {
                let n = room.len().min(bytes.len());
                room[..n].copy_from_slice(&bytes[..n]);
            }
        }
        if self.has_bundle && at == BUNDLE << 20 {
            let header = b"THIMSYBUNDLE1\nid=ab12\n";
            out[..header.len()].copy_from_slice(header);
        }
        out
    }

    fn dd(&mut self, args: &[&str]) -> Option<Vec<u8>> {
        let number = |arg: &str, key| arg.strip_prefix(key).unwrap().parse::<i64>().unwrap();
        if let [from, "bs=1048576", skip, count] = args {
            let read = self.tar.unwrap();
            assert!(from.starts_with("if=") && from.ends_with(DISK), "{from}");
            assert_eq!(number(skip, "skip="), BUNDLE + 1 + read);
            let count = number(count, "count=");
            assert!((1..=8).contains(&count) && read + count <= ARCHIVE_MIB);
            self.tar = Some(read + count);
            self.put("part of an archive");
            return Some(Vec::new());
        }
        let [from, to, "bs=512", skip, count] = args else {
            panic!("dd {args:?}");
        };
        let part = if from.ends_with(GAMES) {
            self.kernel.unwrap() * self.sector
        } else {
            assert!(from.ends_with(DISK));
            0
        };
        let skip = number(skip, "skip=") * 512;
        let bytes = self.bytes(part + skip, number(count, "count=") * 512);
        std::fs::write(to.strip_prefix("of=").unwrap(), bytes).unwrap();
        Some(Vec::new())
    }

    fn mkfs(&mut self, args: &[&str]) -> Option<Vec<u8>> {
        let ["-L", label, node] = args else {
            panic!("mkfs.exfat {args:?}");
        };
        assert!(node.ends_with(GAMES), "{node}");
        let games = &self.entries[&6];
        assert_eq!(self.kernel, Some(games.start), "another part of the card");
        assert_eq!((&games.kind[..], games.start), (RESERVED, self.place));
        assert!(!self.mounted, "formatted while it is mounted");
        let has_game = |files: &BTreeSet<String>| files.contains("a saved game");
        assert!(!self.drive.iter().any(|(_, files)| has_game(files)));
        self.formats += 1;
        let contents = |whole| Contents::ExFat {
            serial: 0x1234_abcd + 0x1_0001 * (self.formats - 1),
            label: (*label).into(),
            length: (games.size * (self.sector / 512)) as u64,
            whole,
        };
        let torn = Some((contents(false), BTreeSet::new()));
        let whole = Some((contents(true), BTreeSet::new()));
        self.drive = torn;
        self.look(); // so much of it may be on the card at a cut
        if !self.is_torn() {
            self.drive = whole;
        }
        Some(Vec::new())
    }

    /// A file onto the mounted drive.
    fn put(&mut self, name: &str) {
        assert!(self.mounted);
        let (_, files) = self.drive.as_mut().unwrap();
        files.insert(name.into());
    }

    /// The end of tar: all of the archive is there, or tar says that it was cut.
    fn unpack(&mut self) -> bool {
        if self.tar.take() != Some(ARCHIVE_MIB) {
            return false;
        }
        self.put("ROMs");
        if self.is_torn() {
            return false;
        }
        self.put("ES-DE");
        for line in PROGRAMS {
            self.put(line.split_once("  ").unwrap().1);
        }
        true
    }

    /// Whether the program that a line of sums names is on the drive.
    fn sha256sum(&mut self, args: &[&str], input: &str, folder: Option<PathBuf>) -> bool {
        assert_eq!(args, ["-c"]);
        let folder = folder.unwrap();
        assert!(self.mounted && folder.ends_with("firstboot.seed/Linux/opt"));
        let line = input.strip_suffix('\n').unwrap();
        assert!(PROGRAMS.contains(&line), "{line}");
        let (_, files) = self.drive.as_ref().unwrap();
        let name = line.split_once("  ").unwrap().1;
        files.contains(name) && self.wrong != Some(name)
    }

    fn cp(&mut self, args: &[&str]) -> Option<Vec<u8>> {
        let ["-r", from, to] = args else {
            panic!("cp {args:?}");
        };
        assert!(self.mounted && to.ends_with("firstboot.seed/"), "{to}");
        let name = Path::new(from).file_name().unwrap().to_str().unwrap();
        let torn = self.is_torn();
        let (_, files) = self.drive.as_mut().unwrap();
        files.insert(format!("part of {name}"));
        if !torn {
            files.insert(name.into());
        }
        Some(Vec::new())
    }

    fn chown(&mut self, args: &[&str], folder: Option<PathBuf>) -> Option<Vec<u8>> {
        let ["-h", "1000:1000", path] = args else {
            panic!("chown {args:?}");
        };
        let path = folder.unwrap_or_default().join(path);
        assert!(path.is_absolute());
        self.nanos.insert(path.symlink_metadata().unwrap().ino());
        Some(Vec::new())
    }

    fn work(&mut self, call: Call) -> Option<Vec<u8>> {
        let args: Vec<_> = call
            .args
            .iter()
            .map(|arg: &OsString| arg.to_str().unwrap())
            .collect();
        let args = &args[..];
        let input = std::str::from_utf8(call.input).unwrap();
        self.calls
            .push(format!("{} {}{input}", call.tool, args.join(" ")));
        match call.tool {
            "sfdisk" => self.sfdisk(args, input),
            "dd" => self.dd(args),
            "mkfs.exfat" => self.mkfs(args),
            "cp" => self.cp(args),
            "sha256sum" => self.sha256sum(args, input, call.folder).then(Vec::new),
            "chown" => self.chown(args, call.folder),
            "partx" => {
                assert!(matches!(args, ["--add", "--nr", "6", _]));
                let start = self.entries[&6].start;
                self.add_partition(6, start);
                Some(Vec::new())
            }
            "mount" => {
                let ["-t", "exfat", node, seed] = args else {
                    panic!("mount {args:?}");
                };
                assert!(node.ends_with(GAMES) && seed.ends_with(SEED));
                assert!(!self.mounted);
                self.set_mounted(true);
                Some(Vec::new())
            }
            "umount" if self.busy > 0 => {
                self.busy -= 1;
                None
            }
            "umount" => {
                self.set_mounted(false);
                Some(Vec::new())
            }
            "sync" => {
                self.drives = vec![self.drive.clone()];
                self.trees = vec![self.tree()];
                Some(Vec::new())
            }
            "thimsy-prop" => Some(Vec::new()),
            other => panic!("{other} {args:?}"),
        }
    }
}

struct Power;

impl System for Card {
    fn run(&mut self, call: Call) -> Option<Vec<u8>> {
        let fails = self.step();
        if self.is_at_fault() {
            self.fault_at = call.tool.into();
        }
        if fails || self.fault == Fault::FailsAfter(self.steps) {
            let is_piece = call.args.iter().any(|arg| arg == "bs=1048576");
            let what = if is_piece { "dd of a piece" } else { call.tool };
            self.failed.insert(what.into());
        }
        if fails {
            return None;
        }
        let done = self.work(call);
        self.check();
        if self.is_torn() {
            self.look();
            resume_unwind(Box::new(Power));
        }
        done.filter(|_| self.fault != Fault::FailsAfter(self.steps))
    }

    fn start(&mut self, call: Call) -> bool {
        let fails = self.step();
        let args = call.args.iter().map(|arg| arg.to_str().unwrap());
        let args: Vec<_> = args.collect();
        let ["-x", "-o", "-f", "-", "-C", seed] = args[..] else {
            panic!("{} {args:?}", call.tool);
        };
        assert!(call.tool == "tar" && seed.ends_with(SEED) && self.tar.is_none());
        self.calls.push(format!("tar {}", args.join(" ")));
        if self.is_at_fault() {
            self.fault_at = "tar".into();
        }
        self.tar = (!fails).then_some(0);
        !fails && self.fault != Fault::FailsAfter(self.steps)
    }

    fn finish(&mut self) -> bool {
        let fails = self.step();
        if self.is_at_fault() {
            self.fault_at = "tar's end".into();
        }
        let done = self.unpack();
        if self.is_torn() {
            self.look();
            resume_unwind(Box::new(Power));
        }
        done && !fails && self.fault != Fault::FailsAfter(self.steps)
    }

    fn change(&mut self, path: &Path) {
        self.step();
        let folder = self.world.path(SEED).join("Linux/opt");
        if let Ok(name) = path.strip_prefix(folder)
            && let Some((_, files)) = &mut self.drive
        {
            assert!(self.mounted);
            let name = name.to_str().unwrap();
            files.remove(name);
            self.deleted.push(name.into());
        }
    }

    fn wait(&mut self) {
        self.step();
    }
}

/// The parts of a filesystem that the first boot reads, each with its place.
fn start_of(contents: &Contents) -> Vec<(u64, Vec<u8>)> {
    let mut boot = vec![0; 512];
    boot[510..].copy_from_slice(b"\x55\xaa");
    match contents {
        Contents::ExFat {
            serial,
            label,
            length,
            whole,
        } => {
            boot[..11].copy_from_slice(b"\xeb\x76\x90EXFAT   ");
            boot[72..80].copy_from_slice(&length.to_le_bytes());
            boot[88..92].copy_from_slice(&256u32.to_le_bytes());
            boot[96..100].copy_from_slice(&4u32.to_le_bytes());
            boot[100..104].copy_from_slice(&serial.to_le_bytes());
            boot[108..110].copy_from_slice(&[9, 3]);
            let mut directory = vec![0; 96];
            directory[0] = 0x83;
            directory[1] = label.len() as u8;
            for (at, c) in label.bytes().enumerate() {
                directory[2 + 2 * at] = c;
            }
            directory[32] = 0x81;
            directory[64] = 0x82;
            let mut parts = vec![(0, boot)];
            if *whole {
                parts.push(((256 + 2 * 8) * 512, directory));
            }
            parts
        }
        Contents::Ext4 => vec![(1024 + 56, b"\x53\xef".to_vec())],
        Contents::Fat => {
            boot[..3].copy_from_slice(b"\xeb\x58\x90");
            boot[11..17].copy_from_slice(&[0, 2, 32, 32, 0, 2]);
            vec![(0, boot)]
        }
    }
}
