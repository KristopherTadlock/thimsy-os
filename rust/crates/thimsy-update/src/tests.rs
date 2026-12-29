// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The updater on image files in a temporary folder: a fake card with the A/B layout (a GPT the test writes, tiny regions
//! from 8 MiB), update files the test packs as ustar archives, and the /run, /sys and /proc files the updater reads under
//! a fake root. formats.rs has the checksums, the record and the manifest; card.rs what the steps do to a card; and
//! power_cuts.rs a power cut at each of their writes. Two tests hold the updater to the programs it shares a format with:
//! the boot script (linux/src/thimsy-update/tests/fixtures/trial.txt) and tools/mkupdate.py there, which one runs.

mod card;
mod formats;
pub mod power;
mod power_cuts;

use std::fmt::Write;
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU32, Ordering};

use crate::disk::Disk;
use crate::gpt::{Entry, Gpt, Guid};
use crate::hash::Sha256;
use crate::record::{self, Record, State};
use crate::update_file::Region;
use crate::updater::{self, Failed, Options, Outcome, RECORD_OFFSET};

const MIB: u64 = 1 << 20;
const SECTOR: u64 = 512;
/// The fake card: uboot 1 MiB, boot 1 MiB, root 2 MiB, each with its spare from 8 MiB, data, info and games behind them.
const DISK_MIB: u64 = 20;

const TYPE_RESERVED: &str = "8DA63339-0007-60C0-C436-083AC8230908";
const TYPE_ROOT: &str = "B921B045-1DF0-41C3-AF44-4C6F280D3FAE";
const TYPE_HOME: &str = "933AC7E1-2EB4-4F13-B844-0E14E2AEF915";
const TYPE_BASIC: &str = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7";

const DEVICE: &str = "anbernic-rg-arc-d";
const FIRST_BOOT: &str = "11111111-2222-3333-4444-555555555555";

const UBOOT_NEXT: usize = Region::Uboot.next_entry();
const BOOT_NEXT: usize = Region::Boot.next_entry();
const ROOT_NEXT: usize = Region::Root.next_entry();

fn lba(mib: u64) -> u64 {
    mib * MIB / SECTOR
}

/// linux/src/thimsy-update, where the update file's writer and the fixture are.
fn source_dir() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../linux/src/thimsy-update")
}

fn sha256_hex(data: &[u8]) -> String {
    let mut sha = Sha256::new();
    sha.update(data);
    sha.hex()
}

fn pattern(length: usize, seed: u8) -> Vec<u8> {
    let mut x = 0x9e37_79b9_u32.wrapping_mul(u32::from(seed) + 1);
    let next = || {
        x = x.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        (x >> 24) as u8
    };
    std::iter::repeat_with(next).take(length).collect()
}

fn guid(text: &str) -> Guid {
    let digits = text.replace('-', "");
    assert_eq!((text.len(), digits.len()), (36, 32), "{text}");
    Guid::from_text_order(std::array::from_fn(|i| {
        u8::from_str_radix(&digits[2 * i..2 * i + 2], 16).unwrap()
    }))
}

fn entry(name: &str, kind: &str, first_mib: u64, mib: u64, id: u8) -> Entry {
    Entry {
        kind: guid(kind),
        unique: Guid(std::array::from_fn(|i| id * 16 + i as u8 + 1)),
        first: lba(first_mib),
        last: lba(first_mib + mib) - 1,
        attributes: 0,
        name: name.into(),
    }
}

/// A ustar archive, as tools/mkupdate.py writes one.
fn tar(members: &[(&str, &[u8])]) -> Vec<u8> {
    let mut out = vec![];
    for (name, data) in members {
        let mut h = [0; 512];
        let mut put = |at: usize, text: &[u8]| h[at..at + text.len()].copy_from_slice(text);
        put(0, name.as_bytes());
        put(100, b"0000644");
        put(108, b"0000000");
        put(116, b"0000000");
        put(124, format!("{:011o}", data.len()).as_bytes());
        put(136, b"00000000000");
        put(148, b"        ");
        put(156, b"0");
        put(257, b"ustar\x0000");
        let sum: u32 = h.iter().map(|b| u32::from(*b)).sum();
        h[148..156].copy_from_slice(format!("{sum:06o}\0 ").as_bytes());
        out.extend(h);
        out.extend(*data);
        out.resize(out.len().next_multiple_of(512), 0);
    }
    out.resize(out.len() + 1024, 0);
    out
}

#[derive(Clone)]
struct Images {
    uboot: Vec<u8>,
    boot: Vec<u8>,
    root: Vec<u8>,
}

/// Which of the images an update file has.
#[derive(Clone, Copy, PartialEq)]
enum With {
    Uboot,
    NoUboot,
}

impl Images {
    fn new(seed: u8) -> Self {
        Self {
            uboot: pattern(400 << 10, seed),
            boot: pattern(800 << 10, seed + 1),
            root: pattern(1800 << 10, seed + 2),
        }
    }

    fn manifest(&self, with: With) -> String {
        let mut text = format!(
            "# test\nformat=1\ndevice={DEVICE}\nfamily=rk3566\nversion=0.2.0\nrelease=test 49\nsignature=none\n"
        );
        let mut image = |name: &str, member: &str, data: &[u8]| {
            let (size, sha256) = (data.len(), sha256_hex(data));
            let pre = format!("image.{name}");
            write!(
                text,
                "{pre}.file={member}\n{pre}.size={size}\n{pre}.sha256={sha256}\n"
            )
            .unwrap();
        };
        if with == With::Uboot {
            image("uboot", "uboot.itb", &self.uboot);
        }
        image("boot", "boot.img", &self.boot);
        image("root", "root.erofs", &self.root);
        text
    }
}

fn put(path: &Path, text: impl AsRef<[u8]>) {
    std::fs::create_dir_all(path.parent().unwrap()).unwrap();
    std::fs::write(path, text).unwrap();
}

/// A unit: its card, with an installed system in the first halves as genimage writes it, and the files that the updater
/// reads.
struct Unit {
    dir: PathBuf,
    installed: Images,
}

impl Drop for Unit {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.dir);
    }
}

impl Unit {
    fn new() -> Self {
        static NEXT: AtomicU32 = AtomicU32::new(0);
        let number = NEXT.fetch_add(1, Ordering::Relaxed);
        let name = format!("thimsy-update-test-{}-{number}", std::process::id());
        let unit = Self {
            dir: std::env::temp_dir().join(name),
            installed: Images {
                uboot: pattern(300 << 10, 1),
                boot: pattern(700 << 10, 2),
                root: pattern(1536 << 10, 3),
            },
        };
        put(&unit.card(), "");
        unit.resize(DISK_MIB);
        let mut table = Gpt::new(lba(DISK_MIB), Guid([0x42; 16]));
        *table.entry_mut(1) = entry("uboot", TYPE_RESERVED, 8, 1, 1);
        *table.entry_mut(2) = entry("boot", TYPE_RESERVED, 10, 1, 2);
        *table.entry_mut(3) = entry("root", TYPE_ROOT, 12, 2, 3);
        *table.entry_mut(4) = entry("data", TYPE_HOME, 16, 1, 4);
        *table.entry_mut(5) = entry("info", TYPE_RESERVED, 17, 1, 5);
        *table.entry_mut(6) = entry("games", TYPE_BASIC, 18, 1, 6);
        let disk = unit.disk();
        table.save(&disk).unwrap();
        disk.write(8 * MIB, &unit.installed.uboot).unwrap();
        disk.write(10 * MIB, &unit.installed.boot).unwrap();
        disk.write(12 * MIB, &unit.installed.root).unwrap();
        unit.boot_from(12, false);
        unit.set_boot_id(FIRST_BOOT);
        unit
    }

    fn file(&self, name: &str) -> PathBuf {
        self.dir.join(name)
    }

    fn card(&self) -> PathBuf {
        self.file("dev/mmcblk1")
    }

    fn resize(&self, mib: u64) {
        let card = std::fs::File::options()
            .write(true)
            .open(self.card())
            .unwrap();
        card.set_len(mib * MIB).unwrap();
    }

    fn disk(&self) -> Disk {
        Disk::open(self.card().as_os_str().as_bytes(), true).unwrap()
    }

    fn options<'a>(&self) -> Options<'a> {
        Options {
            root: self.dir.as_os_str().as_bytes().into(),
            device: DEVICE.into(),
            family: "rk3566".into(),
            chunk: 64 << 10,
            ..Default::default()
        }
    }

    /// The running system: its root's place on the card (sysfs's p3 start), a trial boot or not.
    fn boot_from(&self, root_mib: u64, trial: bool) {
        self.boot_from_disk(root_mib, trial, "0");
    }

    fn boot_from_disk(&self, root_mib: u64, trial: bool, emmc: &str) {
        let about =
            "BOOT_DISK=mmcblk1\nROOT_PART=mmcblk1p3\nDATA_PART=mmcblk1p4\nBOOT_HOW=partuuid\n";
        put(
            &self.file("run/thimsy/bootdisk"),
            format!("{about}BOOT_EMMC={emmc}\n"),
        );
        put(
            &self.file("sys/class/block/mmcblk1p3/start"),
            format!("{}\n", lba(root_mib)),
        );
        let slot = if trial { " thimsy.slot=next" } else { "" };
        put(
            &self.file("proc/cmdline"),
            format!("console=ttyS2 root=PARTUUID=x{slot}\n"),
        );
    }

    fn set_boot_id(&self, id: &str) {
        put(
            &self.file("proc/sys/kernel/random/boot_id"),
            format!("{id}\n"),
        );
    }

    fn update_file(&self, images: &Images, with: With) -> PathBuf {
        self.update_file_with(images, with, &images.manifest(with))
    }

    fn update_file_with(&self, images: &Images, with: With, manifest: &str) -> PathBuf {
        let mut members = vec![("manifest", manifest.as_bytes())];
        if with == With::Uboot {
            members.push(("uboot.itb", &images.uboot));
        }
        members.push(("boot.img", &images.boot));
        members.push(("root.erofs", &images.root));
        let path = self.file("storage/THIMSY/thimsy-linux-0.2.0-anbernic-rg-arc-d.update.tar");
        put(&path, tar(&members));
        path
    }

    /// The first boot of an update that `apply` just wrote, whose root is there.
    fn boot_the_trial(&self, id: &str, root_mib: u64) {
        self.set_boot_id(id);
        assert!(self.uboot_boot());
        self.boot_from(root_mib, true);
    }

    fn table(&self) -> Gpt {
        Gpt::load(&self.disk()).unwrap()
    }

    fn sector(&self, number: u64) -> [u8; SECTOR as usize] {
        let mut sector = [0; _];
        self.disk().read(number * SECTOR, &mut sector).unwrap();
        sector
    }

    fn record(&self) -> Record {
        Record::decode(&self.sector(RECORD_OFFSET / SECTOR)).unwrap_or_default()
    }

    /// Damages the table's first copy, as a write that a power cut tore.
    fn tear_primary_table(&self) {
        self.disk().write(SECTOR + 20, &[1, 2, 3, 4]).unwrap();
    }

    /// What boot.cmd does on each boot of a trial: take a try, or mark it failed when none is left. True when it boots the
    /// new system. (the_trial_is_the_one_the_boot_script_reads holds it to the script's own results.)
    fn uboot_boot(&self) -> bool {
        let mut record = self.record();
        if record.state != State::Trial || self.table().find("boot_next").is_none() {
            return false;
        }
        if record.tries == 0 {
            record.state = State::Failed;
        } else {
            record.tries -= 1;
        }
        let sector: [u8; record::BYTES] = record.encode();
        self.disk().write(RECORD_OFFSET, &sector).unwrap();
        record.state == State::Trial
    }

    /// What D60firstboot's "sfdisk --part-type" does to an entry, while an update is at work.
    fn retype(&self, number: usize, kind: &str) {
        let mut table = self.table();
        table.entry_mut(number).kind = guid(kind);
        table.save(&self.disk()).unwrap();
    }

    /// What the card holds from a MiB on.
    fn sha(&self, mib: u64, length: usize) -> String {
        let mut data = vec![0; length];
        self.disk().read(mib * MIB, &mut data).unwrap();
        sha256_hex(&data)
    }

    fn holds(&self, mib: u64, data: &[u8]) -> bool {
        let mut held = vec![0; data.len()];
        self.disk().read(mib * MIB, &mut held).unwrap();
        held == data
    }
}

fn apply(o: &Options, file: &Path) -> Outcome {
    updater::apply(o, file.as_os_str().as_bytes())
}

fn check(o: &Options, file: &Path) -> Result<crate::update_file::Manifest, Failed> {
    updater::check(o, file.as_os_str().as_bytes())
}

fn reason(outcome: Outcome) -> &'static str {
    outcome.unwrap_err().reason
}

/// What a step that worked did.
#[track_caller]
fn what(outcome: Outcome) -> &'static str {
    outcome.unwrap().what
}
