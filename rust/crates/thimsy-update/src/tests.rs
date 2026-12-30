// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A device to try an update on, in a temporary folder: a card image with the layout of IMPLEMENTATION.md E.6 in small
//! (two boot halves, one system), a folder for the games drive, the /run, /sys and /proc files the updater reads, update
//! files, and what boot.cmd does with the record (linux/tests/test_update_trial.py runs the real script by the same rule).
//! Every system here knows which boot half it belongs to, so that "it starts" can be judged from the bytes on the card.
//!
//! formats.rs has the checksums, the record, the manifest and the list of programs; updates.rs the updater and the start
//! system; programs.rs the programs on the games drive; power_cuts.rs a power cut everywhere.

#[allow(unsafe_code)]
mod fifo;
mod formats;
mod power_cuts;
mod programs;
mod release;
mod updates;
pub mod watch;

use std::collections::BTreeSet;
use std::fs;
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::sync::LazyLock;
use std::sync::atomic::{AtomicU32, Ordering};

use crate::block_map::{self, BLOCK, Run, blocks_of};
use crate::bytes::put32;
use crate::card::{BOOT_ENTRY, BOOT_NEXT_ENTRY, boot_next};
use crate::disk::Disk;
use crate::folder::{self, BACKUP, FOLDERS, NEW};
use crate::gpt::{Entry, Gpt, Guid};
use crate::hash::sha256_hex;
use crate::programs as list;
use crate::record::{OFFSET_A, OFFSET_B, Pair, Record};
use crate::starter::{self, End};
use crate::update_file::Failed;
use crate::updater::{self, Options, Outcome};

const MIB: u64 = 1 << 20;
const SECTOR: u64 = 512;
/// uboot 1 MiB and its spare from 8 MiB, two boot halves of 1 MiB from 10, root 1 MiB from 12, data, info and games behind
/// it, 17 MiB in all.
const HALF_A: u64 = 10;
const HALF_B: u64 = 11;
const ROOT_MIB: u64 = 12;
const DISK_MIB: u64 = 17;

const RESERVED: Guid = Guid::new(0x8da63339_0007_60c0_c436_083ac8230908);
const ROOT: Guid = Guid::new(0xb921b045_1df0_41c3_af44_4c6f280d3fae);
const HOME: Guid = Guid::new(0x933ac7e1_2eb4_4f13_b844_0e14e2aef915);
const BASIC: Guid = Guid::new(0xebd0a0a2_b9e5_4433_87c0_68b6b72699c7);
const LINUX_DATA: Guid = Guid::new(0x0fc63daf_8483_4772_8e79_3d69d8477de4);

const DEVICE: &str = "anbernic-rg-arc-d";
const OTHER_DEVICE: &str = "anbernic-rg353v";
const LAYOUT: &str = "rk3566-1";

fn lba(mib: u64) -> u64 {
    mib * MIB / SECTOR
}

/// linux/src/thimsy-update, where the update file's writer and the fixture are.
fn source_dir() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../linux/src/thimsy-update")
}

fn bytes(path: &Path) -> &[u8] {
    path.as_os_str().as_bytes()
}

fn put(path: &Path, data: impl AsRef<[u8]>) {
    fs::create_dir_all(path.parent().unwrap()).unwrap();
    fs::write(path, data).unwrap();
}

/// Empty when it is not there.
fn read(path: &Path) -> Vec<u8> {
    fs::read(path).unwrap_or_default()
}

fn pattern(length: usize, seed: u32) -> Vec<u8> {
    let mut x = 0x9e37_79b9_u32.wrapping_mul(seed.wrapping_add(1));
    let next = || {
        x = x.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        (x >> 24) as u8
    };
    std::iter::repeat_with(next).take(length).collect()
}

/// A ustar archive, as tools/mkupdate.py writes one.
fn tar<'a>(members: impl IntoIterator<Item = (&'a str, &'a [u8])>) -> Vec<u8> {
    let mut out = vec![];
    for (name, data) in members {
        let mut h = [0; 512];
        let mut put = |at: usize, text: &[u8]| h[at..at + text.len()].copy_from_slice(text);
        put(0, name.as_bytes());
        put(100, b"0000644");
        put(124, format!("{:011o}", data.len()).as_bytes());
        put(148, b"        ");
        put(156, b"0");
        put(257, b"ustar\x0000");
        let sum: u32 = h.iter().map(|b| u32::from(*b)).sum();
        h[148..156].copy_from_slice(format!("{sum:06o}\0 ").as_bytes());
        out.extend(h);
        out.extend(data);
        out.resize(out.len().next_multiple_of(512), 0);
    }
    out.resize(out.len() + 1024, 0);
    out
}

/// One of a version's programs on the games drive.
#[derive(Clone)]
struct Prog {
    id: &'static str,
    folder: &'static str,
    group: &'static str,
    data: Vec<u8>,
}

impl Prog {
    fn new(id: &'static str, length: usize, seed: u32) -> Self {
        Self {
            id,
            folder: id,
            group: id,
            data: pattern(length, seed),
        }
    }

    fn core(self) -> Self {
        Self {
            folder: "retroarch/cores",
            group: "retroarch",
            ..self
        }
    }

    fn path(&self) -> String {
        let sha = &sha256_hex(&self.data)[..12];
        format!("{}/{}-{sha}.img", self.folder, self.id)
    }
}

/// The list as the build writes it (linux/docs/programs.md, 1.3).
fn list_of(programs: &[Prog]) -> String {
    let entries: Vec<String> = programs
        .iter()
        .map(|p| {
            let path = p.path();
            let file = path.rsplit('/').next().unwrap();
            let (size, sha) = (p.data.len(), sha256_hex(&p.data));
            format!(
                "\n    {{\"id\": \"{}\", \"kind\": \"program\", \"group\": \"{}\", \"folder\": \"{}\", \
                 \"file\": \"{file}\", \"size\": {size}, \"sha256\": \"{sha}\"}}",
                p.id, p.group, p.folder
            )
        })
        .collect();
    let entries = entries.join(",");
    format!("{{\n  \"format\": 1,\n  \"programs\": [{entries}\n  ]\n}}\n")
}

/// One version of Thimsy: a system of whole blocks with an EROFS superblock that says how many, and the boot half that goes
/// with it. Versions one behind the other share most blocks.
#[derive(Clone)]
struct Version {
    name: &'static str,
    boot: Vec<u8>,
    root: Vec<u8>,
    /// None: a system without the list.
    programs: Vec<Prog>,
}

impl Version {
    fn new(name: &'static str, seed: u32, blocks: u32) -> Self {
        // A quarter of the blocks is this version's.
        let block = |b| pattern(BLOCK as usize, if b % 4 == 0 { 1000 * seed + b } else { b });
        let mut root: Vec<u8> = (0..blocks).flat_map(block).collect();
        put32(&mut root, 1024, 0xe0f5_e1e2);
        root[1024 + 12] = 12;
        put32(&mut root, 1024 + 36, blocks);
        Self {
            name,
            boot: Self::boot(7000 + seed),
            root,
            programs: vec![],
        }
    }

    fn boot(seed: u32) -> Vec<u8> {
        let mut boot = pattern(24 * 512, seed);
        boot[..8].copy_from_slice(b"THIMSFIT");
        put32(&mut boot, 8, 16); // the FIT: 16 sectors from sector 8 of the half
        put32(&mut boot, 12, 8);
        boot
    }

    fn with(self, programs: Vec<Prog>) -> Self {
        Self { programs, ..self }
    }

    fn list(&self) -> String {
        if self.programs.is_empty() {
            return String::new();
        }
        list_of(&self.programs)
    }
}

/// What an update file is made of; a test changes a part of it.
#[derive(Clone)]
struct Contents {
    kind: &'static str,
    layout: &'static str,
    device: &'static str,
    /// Lines of the manifest.
    extra: String,
    map: Vec<u8>,
    blocks: Vec<u8>,
    boot: Vec<u8>,
    with_boot: bool,
    /// programs.json
    list: String,
    /// The programs' files, by their path below Linux/opt.
    programs: Vec<(String, Vec<u8>)>,
}

fn whole(v: &Version) -> Contents {
    let all = Run {
        first: 0,
        count: blocks_of(v.root.len() as u64),
        own: true,
    };
    Contents {
        kind: "whole",
        layout: LAYOUT,
        device: DEVICE,
        extra: String::new(),
        map: block_map::encode(&[all]),
        blocks: v.root.clone(),
        boot: v.boot.clone(),
        with_boot: true,
        list: v.list(),
        programs: v
            .programs
            .iter()
            .map(|p| (p.path(), p.data.clone()))
            .collect(),
    }
}

fn step(from: &Version, to: &Version) -> Contents {
    let mut blocks = vec![];
    let mut map = vec![];
    let old: Vec<&[u8]> = from.root.chunks(BLOCK as usize).collect();
    for (b, block) in to.root.chunks(BLOCK as usize).enumerate() {
        let same = old.get(b) == Some(&block);
        let first = if same {
            b
        } else {
            blocks.len() / BLOCK as usize
        };
        if !same {
            blocks.extend(block);
        }
        map.push(Run {
            first: first as u32,
            count: 1,
            own: !same,
        });
    }
    let had: BTreeSet<String> = from.programs.iter().map(Prog::path).collect();
    let all = whole(to);
    Contents {
        kind: "step",
        extra: format!(
            "from.version={}\nfrom.root.size={}\nfrom.root.sha256={}\n",
            from.name,
            from.root.len(),
            sha256_hex(&from.root)
        ),
        map: block_map::encode(&map),
        blocks,
        with_boot: from.boot != to.boot,
        programs: all
            .programs
            .into_iter()
            .filter(|p| !had.contains(&p.0))
            .collect(),
        ..all
    }
}

impl Contents {
    fn archive(&self, to: &Version) -> Vec<u8> {
        let Self {
            kind,
            layout,
            device,
            extra,
            list,
            ..
        } = self;
        let mut manifest = format!(
            "# test\nformat=2\nkind={kind}\nlayout={layout}\ndevice={device}\nfamily=rk3566\nversion={}\n\
             signature=none\n{extra}root.size={}\nroot.sha256={}\nroot.map.sha256={}\nroot.blocks.sha256={}\n\
             boot.size={}\nboot.sha256={}\n",
            to.name,
            to.root.len(),
            sha256_hex(&to.root),
            sha256_hex(&self.map),
            sha256_hex(&self.blocks),
            self.boot.len(),
            sha256_hex(&self.boot)
        );
        if !list.is_empty() {
            let (size, sha) = (list.len(), sha256_hex(list.as_bytes()));
            manifest += &format!("needs=programs\nprograms.size={size}\nprograms.sha256={sha}\n");
        }
        let named: Vec<String> = self
            .programs
            .iter()
            .map(|p| format!("programs/{}", p.0))
            .collect();
        let mut members = vec![("manifest", manifest.as_bytes())];
        if !list.is_empty() {
            members.push(("programs.json", list.as_bytes()));
        }
        members.push(("root.map", &self.map));
        if self.with_boot {
            members.push(("boot.img", &self.boot));
        }
        members.push(("root.blocks", &self.blocks));
        let programs = named.iter().zip(&self.programs);
        members.extend(programs.map(|(name, p)| (&name[..], &p.1[..])));
        tar(members)
    }
}

/// What a start is, by boot.cmd's rule.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Boot {
    Normal,
    Trial,
    Start,
}

struct Device {
    dir: PathBuf,
    disk: PathBuf,
    games: PathBuf,
    /// The running version's name.
    version: std::cell::Cell<&'static str>,
    without_backup: bool,
    starts: std::cell::Cell<u32>,
}

impl Drop for Device {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.dir);
    }
}

fn entry(name: &str, kind: Guid, first_mib: u64, mib: u64) -> Entry {
    Entry {
        kind,
        unique: Guid(std::array::from_fn(|i| {
            (first_mib as usize * 16 + i + 1) as u8
        })),
        first: lba(first_mib),
        last: lba(first_mib + mib) - 1,
        attributes: 0,
        name: name.into(),
    }
}

impl Device {
    /// In memory where there is a place for it: the power cuts make thousands of cards and flush each write.
    fn new(installed: &Version) -> Self {
        static NEXT: AtomicU32 = AtomicU32::new(0);
        LazyLock::force(&release::RELEASE);
        let number = NEXT.fetch_add(1, Ordering::Relaxed);
        let name = format!("thimsy-update-test-{}-{number}", std::process::id());
        let memory = Path::new("/dev/shm");
        let base = if fs::create_dir(memory.join(&name)).is_ok() {
            memory.into()
        } else {
            std::env::temp_dir()
        };
        let dir = base.join(name);
        let d = Self {
            disk: dir.join("dev/mmcblk1"),
            games: dir.join("storage/THIMSY"),
            version: installed.name.into(),
            without_backup: false,
            starts: 0.into(),
            dir,
        };
        fs::create_dir_all(&d.games).unwrap();
        d.put("run/thimsy/bootdisk", "BOOT_DISK=mmcblk1\nROOT_PART=mmcblk1p3\nDATA_PART=mmcblk1p4\nBOOT_HOW=partuuid\nBOOT_EMMC=0\n");
        d.put(
            "sys/class/block/mmcblk1p3/start",
            format!("{}\n", lba(ROOT_MIB)),
        );
        d.put("sys/class/block/mmcblk1p6/dev", "179:6\n");
        d.mount_games(true);
        d.put("usr/share/thimsy/card-layout", format!("layout={LAYOUT}\n"));
        d.make_card(installed);
        d.running_list(installed);
        for p in &installed.programs {
            put(&d.program(p), &p.data);
        }
        d.booted(Boot::Normal);
        d
    }

    fn put(&self, name: &str, data: impl AsRef<[u8]>) {
        put(&self.dir.join(name), data);
    }

    fn options<'a>(&self) -> Options<'a> {
        Options {
            root: bytes(&self.dir).into(),
            device: DEVICE.into(),
            family: "rk3566".into(),
            version: self.version.get().into(),
            language: "de-DE".into(),
            without_backup: self.without_backup,
            ..Default::default()
        }
    }

    fn start_options<'a>(&self) -> starter::Options<'a> {
        starter::Options {
            disk: bytes(&self.disk).into(),
            games: Some(bytes(&self.games).into()),
            device: DEVICE.into(),
            layout: LAYOUT.into(),
            say: Box::new(|_, _| {}),
            wait_for_power: Box::new(|| {}),
            log: Box::new(|_| {}),
        }
    }

    fn apply(&self, file: &Path) -> Outcome {
        updater::apply(&self.options(), bytes(file))
    }

    fn commit(&self) -> Outcome {
        updater::commit(&self.options())
    }

    fn settle(&self) -> Outcome {
        updater::settle(&self.options())
    }

    /// The start system's turn.
    fn start(&self) -> End {
        starter::start_system(&self.start_options())
    }

    /// The games drive is mounted when the session has checked it, often only after the menu shows.
    fn mount_games(&self, on: bool) {
        let games = "31 1 179:6 / /storage/THIMSY rw,nosuid shared:3 - exfat /dev/mmcblk1p6 rw\n";
        let root = "30 1 179:3 / / ro - erofs /dev/root ro\n";
        let text = format!("{root}{}", if on { games } else { "" });
        self.put("proc/self/mountinfo", text);
    }

    fn card(&self) -> Disk {
        Disk::open(bytes(&self.disk), true).unwrap()
    }

    fn write_card(&self, at: u64, data: &[u8]) {
        self.card().write(at, data).unwrap();
    }

    /// The card as the image leaves it, on a larger card: the backup table where the image ends, not at the card's end, the
    /// image's own GUIDs (version 5), info still a drive, and no games entry.
    fn as_written(&self) {
        self.change_table(|table| {
            *table.entry_mut(5) = entry("info", BASIC, 14, 1);
            *table.entry_mut(6) = Entry::default();
            for n in 1..=5 {
                table.entry_mut(n).unique.0[7] = 0x50;
                table.entry_mut(n).unique.0[8] = 0x80;
            }
        });
        self.write_card(DISK_MIB * MIB - 33 * SECTOR, &[0; 33 * SECTOR as usize]);
    }

    fn make_card(&self, v: &Version) {
        put(&self.disk, "");
        let file = fs::File::options().write(true).open(&self.disk).unwrap();
        file.set_len(DISK_MIB * MIB).unwrap();
        self.write_card(HALF_A * MIB, &v.boot);
        self.write_card(ROOT_MIB * MIB, &v.root);
        let mut first = [0; 16];
        first[0] = 0x42;
        let mut table = Gpt::new(lba(DISK_MIB), Guid(first));
        *table.entry_mut(1) = entry("uboot", RESERVED, 8, 1);
        *table.entry_mut(2) = entry("boot", RESERVED, HALF_A, 1);
        *table.entry_mut(3) = entry("root", ROOT, ROOT_MIB, 1);
        *table.entry_mut(4) = entry("data", HOME, 13, 1);
        *table.entry_mut(5) = entry("info", RESERVED, 14, 1);
        *table.entry_mut(6) = entry("games", BASIC, 15, 1);
        table.save(&self.card()).unwrap();
        Record::default().write(&self.card()).unwrap();
    }

    /// An update file on the games drive.
    fn file(&self, contents: &Contents, to: &Version, name: &str) -> PathBuf {
        let path = self.games.join(format!("{name}.update.tar"));
        put(&path, contents.archive(to));
        path
    }

    /// The list of the system that runs, in its /usr.
    fn running_list(&self, v: &Version) {
        let name = &list::LIST[1..];
        if v.programs.is_empty() {
            let _ = fs::remove_file(self.dir.join(name));
        } else {
            self.put(name, v.list());
        }
    }

    fn opt(&self) -> PathBuf {
        self.games.join(list::FOLDER)
    }

    fn program(&self, p: &Prog) -> PathBuf {
        self.opt().join(p.path())
    }

    fn has_program(&self, p: &Prog) -> bool {
        read(&self.program(p)) == p.data
    }

    /// Every file below Linux/opt.
    fn program_files(&self) -> BTreeSet<String> {
        fn below(top: &Path, folder: &Path, out: &mut BTreeSet<String>) {
            for file in fs::read_dir(folder).into_iter().flatten().flatten() {
                if file.file_type().unwrap().is_dir() {
                    below(top, &file.path(), out);
                } else {
                    let name = file.path().strip_prefix(top).unwrap().to_owned();
                    out.insert(name.into_os_string().into_string().unwrap());
                }
            }
        }
        let mut out = BTreeSet::new();
        below(&self.opt(), &self.opt(), &mut out);
        out
    }

    /// The files a running system of this start has: its command line and a boot id of its own.
    fn booted(&self, kind: Boot) {
        let slot = if kind == Boot::Trial {
            " thimsy.slot=next"
        } else {
            ""
        };
        let line = format!("console=ttyS2 root=PARTUUID=x thimsy.loader=1{slot}\n");
        self.put("proc/cmdline", line);
        self.starts.update(|n| n + 1);
        let id = format!("boot-{}\n", self.starts.get());
        self.put("proc/sys/kernel/random/boot_id", id);
    }

    /// boot.cmd's rule. Its two writes are the card's, so a power cut can come between them too.
    fn loader(&self) -> Boot {
        let (card, table, records) = (self.card(), self.table(), self.records());
        let mut record = records.value;
        let mut go = record.go;
        if go == 1 && boot_next(&table).is_none() {
            go = 0;
        }
        if go != 0 && record.tries == 0 {
            go = record.otherwise;
        } else if go != 0 {
            record.tries -= 1;
            let mut order = [OFFSET_A, OFFSET_B];
            if records.good_a {
                order.reverse();
            }
            for at in order {
                card.write(at, &record.encode()).unwrap();
                card.flush().unwrap();
            }
        }
        [Boot::Normal, Boot::Trial, Boot::Start][go as usize]
    }

    fn table(&self) -> Gpt {
        Gpt::load(&self.card()).unwrap()
    }

    fn change_table(&self, change: impl FnOnce(&mut Gpt)) {
        let mut table = self.table();
        change(&mut table);
        table.save(&self.card()).unwrap();
    }

    fn records(&self) -> Pair {
        Pair::read(&self.card()).unwrap()
    }

    fn change_record(&self, change: impl FnOnce(&mut Record)) {
        let mut record = self.records().value;
        change(&mut record);
        record.write(&self.card()).unwrap();
    }

    fn card_has(&self, mib: u64, want: &[u8]) -> bool {
        let mut have = vec![0; want.len()];
        self.card().read(mib * MIB, &mut have).unwrap();
        have == want
    }

    /// The version that a start of this kind runs, whole and with its own kernel. None when it would not run.
    fn runs(&self, kind: Boot, versions: &[&Version]) -> Option<usize> {
        let table = self.table();
        let number = if kind == Boot::Trial {
            BOOT_NEXT_ENTRY
        } else {
            BOOT_ENTRY
        };
        let half = table.entry(number).first * SECTOR / MIB;
        versions
            .iter()
            .position(|v| self.card_has(half, &v.boot) && self.card_has(ROOT_MIB, &v.root))
    }

    /// One of the update's files on the games drive.
    fn left(&self, name: &str) -> PathBuf {
        self.games.join(folder::UPDATE).join(name)
    }

    fn there(&self, name: &str) -> bool {
        self.left(name).exists()
    }

    /// No update is under way, and nothing of one is left.
    fn clean(&self) -> bool {
        let (records, table) = (self.records(), self.table());
        records.same
            && records.value == Record::default()
            && boot_next(&table).is_none()
            && !table.from_backup()
            && table.other_copy_same(&self.card())
            && ![BACKUP, NEW, FOLDERS].iter().any(|name| self.there(name))
    }
}

/// The reason of a step that failed.
#[track_caller]
fn reason(outcome: Outcome) -> String {
    let Failed { reason, .. } = outcome.unwrap_err();
    String::from_utf8(reason).unwrap()
}

/// What a step that worked did.
#[track_caller]
fn what(outcome: Outcome) -> &'static str {
    outcome.unwrap().what
}
