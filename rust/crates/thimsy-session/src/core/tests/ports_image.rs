// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! PortMaster's image file: the drive and the sizes, and the order of the steps with a fake system and with each step
//! failing.

use std::collections::BTreeMap;

use thimsy_base::sys::{EBUSY, EIO, ENOENT, ENOSPC};

use crate::core::ports_image::*;
use crate::testing::text;

fn drive(id: &str) -> Drive {
    Drive {
        id: id.into(),
        path: format!("/storage/{id}").into(),
        fs: b"exfat".into(),
        boot_disk: false,
        writable: true,
    }
}

fn boot_drive(id: &str) -> Drive {
    Drive {
        boot_disk: true,
        ..drive(id)
    }
}

const INCOMPAT: u32 = 0x2c2;
const COMPAT: u32 = 0x23c;
const RO_COMPAT: u32 = 0x46b;

/// The first 2048 bytes of an ext4 file system of 4 KiB blocks, with these feature sets (incompat, compat, ro_compat).
fn superblock_with(bytes: u64, free: u64, id: u8, features: (u32, u32, u32)) -> Vec<u8> {
    let mut s = vec![0; 2048];
    let mut put = |at: usize, value: &[u8]| s[1024 + at..][..value.len()].copy_from_slice(value);
    let (blocks, free) = ((bytes / 4096).to_le_bytes(), (free / 4096).to_le_bytes());
    put(0x04, &blocks[..4]);
    put(0x150, &blocks[4..]);
    put(0x0c, &free[..4]);
    put(0x158, &free[4..]);
    put(0x18, &[2]);
    put(0x38, &[0x53, 0xef]);
    put(0x5c, &features.1.to_le_bytes());
    put(0x60, &features.0.to_le_bytes());
    put(0x64, &features.2.to_le_bytes());
    put(0x68, &[id; 16]);
    s
}

fn superblock(bytes: u64, free: u64, id: u8) -> Vec<u8> {
    superblock_with(bytes, free, id, (INCOMPAT, COMPAT, RO_COMPAT))
}

fn uuid_of(id: u8) -> String {
    let all = format!("{id:02x}").repeat(16);
    let part = |from: usize, to: usize| &all[from..to];
    [
        part(0, 8),
        part(8, 12),
        part(12, 16),
        part(16, 20),
        part(20, 32),
    ]
    .join("-")
}

// ---- The drive ------------------------------------------------------------------------------------------------------

#[test]
fn reads_the_mounted_drives() {
    let d = parse_drives(
        br#"{"version":1,"volumes":[
        {"id":"9602-C755","state":"mounted","path":"/storage/9602-C755","fs":"exfat","boot_disk":true,"read_only":false},
        {"id":"1111-2222","state":"ejected","path":"/storage/1111-2222","fs":"exfat","boot_disk":false,"read_only":false},
        {"id":"AAAA-BBBB","state":"mounted","path":"/storage/AAAA-BBBB","fs":"vfat","boot_disk":false,"read_only":true}]}"#,
    );
    assert_eq!(d.len(), 2);
    assert_eq!(text(&d[0].path), "/storage/9602-C755");
    assert!(d[0].boot_disk);
    assert!(d[0].writable);
    assert!(!d[1].writable);
    assert!(parse_drives(b"").is_empty());
    assert!(parse_drives(b"[1]").is_empty());
}

#[test]
fn two_cards() {
    let both = [boot_drive("A"), drive("B")];
    let pick = |drives: &[Drive], card: &str, have: &[&str]| {
        let has = |d: &Drive| have.contains(&&text(&d.id)[..]);
        match choose_drive(drives, card.as_bytes(), has) {
            Some((drive, true)) => text(&drive.id) + "+",
            Some((drive, false)) => text(&drive.id),
            None => "-".into(),
        }
    };
    assert_eq!(pick(&both, "", &[]), "A"); // a new image goes on the boot card
    assert_eq!(pick(&both, "B", &[]), "B"); // or on the emulators' files' card
    assert_eq!(pick(&both, "gone", &[]), "A");
    assert_eq!(pick(&both, "", &["B"]), "B+"); // one image: that one, whatever card it is on
    assert_eq!(pick(&both, "A", &["B"]), "B+");
    assert_eq!(pick(&both, "", &["A", "B"]), "A+");
    assert_eq!(pick(&both, "B", &["A", "B"]), "B+");
    let read_only = Drive {
        writable: false,
        ..boot_drive("A")
    };
    assert_eq!(pick(&[read_only], "", &["A", "B"]), "-");
    assert_eq!(pick(&[], "", &["A", "B"]), "-");
    // Of two that are alike the first.
    assert_eq!(pick(&[drive("B"), drive("C")], "", &[]), "B");
}

#[test]
fn the_drive_of_an_image_file() {
    assert_eq!(text(drive("A").image()), "/storage/A/Thimsy/PortMaster.img");
    let of = |image: &str| drive_of_image(image.as_bytes()).map(text);
    let a = of("/storage/A/Thimsy/PortMaster.img");
    assert_eq!(a.as_deref(), Some("/storage/A"));
    assert_eq!(of("/storage/thimsy/packs/syncthing.erofs"), None);
    assert_eq!(of(""), None);
}

// ---- The sizes ------------------------------------------------------------------------------------------------------

#[test]
fn new_sizes() {
    let exfat = |free| new_image_size(b"exfat", free);
    assert_eq!(exfat(100 * GIB), Some(4 * GIB));
    assert_eq!(exfat(10 * GIB), Some(2560 * MIB)); // a quarter of a small card's room
    assert_eq!(exfat(GIB), Some(MIN_IMAGE));
    assert_eq!(exfat(MIN_IMAGE + LEAVE_ON_CARD), Some(MIN_IMAGE));
    assert_eq!(exfat(MIN_IMAGE + LEAVE_ON_CARD - 1), None);
    assert_eq!(exfat(0), None);
    assert_eq!(new_image_size(b"vfat", 30 * GIB), Some(GIB)); // FAT writes all of it
}

#[test]
fn grown_sizes() {
    let exfat = |size, image, card| grown_image_size(b"exfat", size, image, card);
    // Nothing while three quarters of the room it should have are free.
    assert_eq!(exfat(4 * GIB, 3 * GIB, 90 * GIB), None);
    assert_eq!(exfat(4 * GIB, GIB, 90 * GIB), Some(7 * GIB));
    // A small card: a quarter of what is free together, so it does not eat the card start by start.
    assert_eq!(exfat(4 * GIB, 0, 4 * GIB), Some(5 * GIB));
    assert_eq!(exfat(5 * GIB, GIB, 3 * GIB), None);
    // A full card, and one where the step is not worth it.
    assert_eq!(exfat(4 * GIB, 0, LEAVE_ON_CARD), None);
    assert_eq!(exfat(4 * GIB, 0, 800 * MIB), None);
    // FAT: in small steps, and never to 4 GB.
    let fat = |size| grown_image_size(b"vfat", size, 0, 20 * GIB);
    assert_eq!(fat(GIB), Some(2 * GIB));
    assert_eq!(fat(3584 * MIB), Some(MAX_FILE_FAT));
    assert_eq!(fat(MAX_FILE_FAT), None);
    const { assert!(MAX_FILE_FAT < 0xffff_ffff) };
}

#[test]
fn a_superblock_is_read_or_refused() {
    let parse = |head: &[u8]| Ext4Super::parse(head);
    let s = parse(&superblock(20 * GIB, 5 * GIB, 0xab)).expect("a superblock");
    assert_eq!(s.bytes, 20 * GIB);
    assert_eq!(s.free_bytes, 5 * GIB);
    assert_eq!(s.uuid, "abababab-abab-abab-abab-abababababab");
    assert!(s.known_features());
    for (feature, known) in [
        (0x4, true),      // a journal to replay
        (0x10000, false), // encryption
        (0x8, false),     // a journal device
    ] {
        let head = superblock_with(GIB, 0, 1, (INCOMPAT | feature, COMPAT, RO_COMPAT));
        let s = parse(&head).expect("a superblock");
        assert_eq!(s.known_features(), known, "{feature:#x}");
    }
    assert_eq!(parse(b""), None);
    assert_eq!(parse(&[0; 2048]), None);
    let mut odd = superblock(GIB, 0, 1);
    odd[1024 + 0x18] = 60; // a block of 2^70 bytes
    assert_eq!(parse(&odd), None);
    odd[1024 + 0x18..][..4].fill(0xff);
    assert_eq!(parse(&odd), None);
    assert_eq!(parse(&superblock(GIB, 2 * GIB, 1)), None);
}

// ---- The steps ------------------------------------------------------------------------------------------------------

const IMG: &str = "/storage/A/Thimsy/PortMaster.img";
const PART: &str = "/storage/A/Thimsy/PortMaster.img.new";
const FILL: &str = "/run/thimsy-ports/image";

#[derive(Clone, Default)]
struct File {
    head: Vec<u8>,
    size: u64,
    /// The file system's own files
    inside: Vec<&'static str>,
}

struct FakeIo {
    files: BTreeMap<String, File>,
    texts: BTreeMap<String, Vec<u8>>,
    /// /storage/ports without an image
    plain: Vec<&'static str>,
    /// at -> image
    mounts: BTreeMap<String, String>,
    card_free: u64,
    data_free: u64,
    port_master_in_plain: bool,
    /// Plain folders set aside
    old: BTreeMap<String, Vec<&'static str>>,
    /// The superblock is half written: e2fsck cannot open it.
    torn: bool,
    /// The image is still mounted in another namespace.
    elsewhere: bool,
    /// A step's first words ("allocate", "e2fsck -p", "copy") -> its result
    fails: BTreeMap<&'static str, i32>,
    steps: Vec<String>,
}

impl Default for FakeIo {
    fn default() -> Self {
        Self {
            files: BTreeMap::new(),
            texts: BTreeMap::new(),
            plain: Vec::new(),
            mounts: BTreeMap::new(),
            card_free: 100 * GIB,
            data_free: 200 * MIB,
            port_master_in_plain: false,
            old: BTreeMap::new(),
            torn: false,
            elsewhere: false,
            fails: BTreeMap::new(),
            steps: Vec::new(),
        }
    }
}

fn short_name(path: &[u8]) -> String {
    match &text(path)[..] {
        IMG => "IMG".into(),
        PART => "PART".into(),
        FILL => "FILL".into(),
        PORTS_DIR => "PORTS".into(),
        other => other.into(),
    }
}

impl FakeIo {
    /// One with these files in the plain folder.
    fn with_plain(plain: &[&'static str]) -> Self {
        Self {
            plain: plain.to_vec(),
            ..Self::default()
        }
    }

    /// One whose card has an image that this device knows.
    fn with_image(size: u64, free: u64) -> Self {
        let mut io = Self::default();
        io.image(size, free);
        let known = format!("{}\n", uuid_of(0x55));
        io.texts.insert(KNOWN_IMAGES.into(), known.into());
        io
    }

    fn image(&mut self, size: u64, free: u64) {
        let file = File {
            head: superblock(size, free, 0x55),
            size,
            inside: Vec::new(),
        };
        self.files.insert(IMG.into(), file);
    }

    fn img(&mut self) -> &mut File {
        self.files.get_mut(IMG).expect("the image")
    }

    fn status(&mut self, what: &str, rest: &str) -> i32 {
        self.steps.push(format!("{what} {rest}").trim_end().into());
        self.fails.get(what).copied().unwrap_or(0)
    }

    fn step(&mut self, what: &str, rest: &str) -> Done {
        match self.status(what, rest) {
            0 => Ok(()),
            errno => Err(errno),
        }
    }

    /// Runs a job on the card, and the steps it took.
    fn job(&mut self, goal: Goal) -> Outcome {
        self.job_with(goal, false, false)
    }

    fn job_with(&mut self, goal: Goal, mounted: bool, parked: bool) -> Outcome {
        self.steps.clear();
        let drive = Some(boot_drive("A"));
        let job = Job {
            goal,
            drive,
            mounted,
            parked,
        };
        run_job(self, &job)
    }
}

impl PortsIo for FakeIo {
    fn kind(&mut self, path: &[u8]) -> FileKind {
        let path = text(path);
        let program = path == "/storage/ports/PortMaster/PortMaster.sh";
        if self.files.contains_key(&path) || (program && self.port_master_in_plain) {
            FileKind::File
        } else if self.old.contains_key(&path) {
            FileKind::Folder
        } else {
            FileKind::None
        }
    }

    fn free_bytes(&mut self, path: &[u8]) -> Option<u64> {
        let data = path == DATA_DIR.as_bytes();
        Some(if data { self.data_free } else { self.card_free })
    }

    fn read_head(&mut self, path: &[u8]) -> Option<(Vec<u8>, u64)> {
        let file = self.files.get(&text(path))?;
        Some((file.head.clone(), file.size))
    }

    fn write_super(&mut self, path: &[u8], head: &[u8]) -> Done {
        self.step("super back", "")?;
        self.files.entry(text(path)).or_default().head = head.to_vec();
        self.torn = false;
        Ok(())
    }

    fn make_folder(&mut self, _path: &[u8], _nanos: bool) -> Done {
        Ok(())
    }

    fn allocate(&mut self, path: &[u8], size: u64) -> Done {
        let what = format!("{} {}", short_name(path), size / MIB);
        self.step("allocate", &what)?;
        let file = self.files.entry(text(path)).or_default();
        self.card_free -= size - file.size;
        file.size = size;
        Ok(())
    }

    fn make_sparse(&mut self, path: &[u8], size: u64) -> Done {
        self.files.entry(text(path)).or_default().size = size;
        Ok(())
    }

    fn write_blocks(&mut self, from: &[u8], to: &[u8]) -> Done {
        self.step("write", &short_name(to))?;
        let head = self.files[&text(from)].head.clone();
        self.files.entry(text(to)).or_default().head = head;
        Ok(())
    }

    fn run(&mut self, argv: &[&[u8]]) -> i32 {
        let words: Vec<_> = argv.iter().map(text).collect();
        let (file, words) = words.split_last().expect("a program's file");
        match &words[0][..] {
            "mke2fs" => {
                let status = self.status("mke2fs", "");
                if status == 0 {
                    let file = self.files.entry(file.clone()).or_default();
                    file.head = superblock(file.size, file.size, 0x77);
                }
                status
            }
            "e2fsck" => {
                let status = self.status(&words.join(" "), "");
                if self.torn { 8 } else { status }
            }
            program => {
                assert_eq!(program, "resize2fs");
                let status = self.status("resize2fs", "");
                if status == 0 {
                    let file = self.files.entry(file.clone()).or_default();
                    let s = Ext4Super::parse(&file.head).expect("a file system");
                    let free = s.free_bytes + file.size - s.bytes;
                    let id = file.head[1024 + 0x68];
                    file.head = superblock(file.size, free, id);
                }
                status
            }
        }
    }

    fn mount_image(&mut self, image: &[u8], at: &[u8]) -> Done {
        let what = format!("{} {}", short_name(image), short_name(at));
        self.step("mount", &what)?;
        self.mounts.insert(text(at), text(image));
        Ok(())
    }

    fn in_use(&mut self, image: &[u8]) -> bool {
        self.elsewhere || self.mounts.values().any(|m| *m == text(image))
    }

    fn unmount(&mut self, at: &[u8]) -> Done {
        self.step("unmount", &short_name(at))?;
        self.mounts.remove(&text(at));
        Ok(())
    }

    fn give_to_nano(&mut self, _path: &[u8]) -> Done {
        Ok(())
    }

    fn rename(&mut self, from: &[u8], to: &[u8]) -> Done {
        if from == PORTS_DIR.as_bytes() {
            self.step("set aside", "")?;
            let plain = std::mem::take(&mut self.plain);
            self.old.insert(text(to), plain);
            return Ok(());
        }
        self.step("rename", &short_name(to))?;
        let file = self.files.remove(&text(from)).expect("a file to rename");
        self.files.insert(text(to), file);
        Ok(())
    }

    fn remove_file(&mut self, path: &[u8]) -> Done {
        let path = text(path);
        if self.texts.remove(&path).is_some() {
            return Ok(());
        }
        let file = self.files.remove(&path).ok_or(ENOENT)?;
        if path.starts_with("/storage/") {
            self.card_free += file.size;
        }
        Ok(())
    }

    fn remove_folder(&mut self, path: &[u8]) -> Done {
        // Never the ports' own folder, nor the image.
        assert!(self.old.contains_key(&text(path)), "{}", text(path));
        assert!(self.mounts.contains_key(PORTS_DIR));
        self.step("remove old", "")?;
        self.old.remove(&text(path));
        Ok(())
    }

    fn has_contents(&mut self, _path: &[u8]) -> bool {
        !self.plain.is_empty()
    }

    fn copy_contents(&mut self, _from: &[u8], to: &[u8]) -> Done {
        self.step("copy", &short_name(to))?;
        let image = self.mounts[&text(to)].clone();
        self.files.entry(image).or_default().inside = self.plain.clone();
        Ok(())
    }

    fn sync_at(&mut self, path: &[u8]) -> Done {
        self.step("sync", &short_name(path))
    }

    fn read_text(&mut self, path: &[u8]) -> Vec<u8> {
        self.texts.get(&text(path)).cloned().unwrap_or_default()
    }

    fn write_text(&mut self, path: &[u8], what: &[u8]) -> Done {
        let head = path == SAVED_HEAD.as_bytes();
        self.step(if head { "keep super" } else { "remember" }, "")?;
        self.texts.insert(text(path), what.to_vec());
        Ok(())
    }

    fn log(&mut self, _line: &str) {}
}

#[test]
fn made_at_port_masters_first_start() {
    let mut io = FakeIo::default();
    assert_eq!(io.job(Goal::Browser), Outcome::Mounted);
    let want = [
        "allocate PART 4096",
        "mke2fs",
        "write PART",
        "sync PART",
        "rename IMG",
        "sync /storage/A",
        "remember",
        "mount IMG PORTS",
    ];
    assert_eq!(io.steps, want);
    assert_eq!(io.mounts[PORTS_DIR], IMG);
    assert_eq!(text(&io.texts[KNOWN_IMAGES]), uuid_of(0x77) + "\n");
    assert_eq!(io.files.len(), 1); // no work file left
}

#[test]
fn a_drive_makes_none() {
    let mut io = FakeIo::default();
    assert_eq!(io.job(Goal::Attach), Outcome::Folder);
    assert!(io.steps.is_empty());
}

/// The game that comes with the image is in the plain folder: it and its saves move in at its first start.
#[test]
fn made_at_a_ports_first_start() {
    let mut io = FakeIo::with_plain(&["game"]);
    assert_eq!(io.job(Goal::Port), Outcome::Mounted);
    assert_eq!(io.img().inside, ["game"]);
    assert_eq!(io.mounts[PORTS_DIR], IMG);
}

/// What the step `what` gives when it fails: an errno, or a program's status.
fn failure(what: &str) -> i32 {
    if what == "mke2fs" { 1 } else { EIO }
}

/// Whatever fails, the port starts where it is; only once it has moved in there is nothing else to start.
#[test]
fn a_port_starts_in_the_folder_where_no_image_can_be_made() {
    let mut full = FakeIo::with_plain(&["game"]);
    full.card_free = 300 * MIB;
    full.data_free = 0; // which PortMaster would refuse
    assert_eq!(full.job(Goal::Port), Outcome::Folder);
    for bad in [
        "allocate",
        "mke2fs",
        "write",
        "mount",
        "copy",
        "sync",
        "unmount",
        "rename",
        "set aside",
    ] {
        let mut io = FakeIo::with_plain(&["game"]);
        io.data_free = 0;
        io.fails.insert(bad, failure(bad));
        let outcome = io.job(Goal::Port);
        if bad == "set aside" {
            // Both have it, and the image is the ports' now.
            assert_eq!(outcome, Outcome::Mounted);
        } else {
            assert_eq!(outcome, Outcome::Folder, "{bad}");
            assert_eq!(io.plain, ["game"], "{bad}");
        }
    }
    // Empty, so nothing is mounted for a copy: the mount that fails is the last step.
    let mut last = FakeIo::default();
    last.fails.insert("mount", EIO);
    assert_eq!(last.job(Goal::Port), Outcome::Failed);
    assert!(last.files.contains_key(IMG));
}

/// The owner's card: PortMaster and its ports are in the plain folder.
#[test]
fn what_is_there_moves_in() {
    let mut io = FakeIo::with_plain(&["PortMaster", "Game.sh", "game"]);
    assert_eq!(io.job(Goal::Browser), Outcome::Mounted);
    let want = [
        "allocate PART 4096",
        "mke2fs",
        "write PART",
        "mount PART FILL",
        "copy FILL",
        "sync FILL",
        "unmount FILL",
        "sync PART",
        "rename IMG",
        "sync /storage/A",
        "remember",
        "set aside",
        "mount IMG PORTS",
        "remove old",
    ];
    assert_eq!(io.steps, want);
    assert_eq!(io.img().inside, ["PortMaster", "Game.sh", "game"]);
    assert!(io.plain.is_empty());
    assert!(io.old.is_empty());
}

/// A port parked behind the home goes on saving in the plain folder: a copy would miss that, and the removal would take
/// it.
#[test]
fn nothing_moves_while_a_port_is_parked() {
    let mut io = FakeIo::with_plain(&["game"]);
    assert_eq!(io.job_with(Goal::Browser, false, true), Outcome::Folder);
    assert!(io.steps.is_empty());
    assert_eq!(io.job_with(Goal::Browser, false, false), Outcome::Mounted);
    assert_eq!(io.img().inside, ["game"]);
}

/// Whichever step fails, the ports are whole in one of the two places, and the next start finishes.
#[test]
fn no_steps_failure_loses_the_ports() {
    for bad in [
        "allocate",
        "mke2fs",
        "write",
        "mount",
        "copy",
        "sync",
        "unmount",
        "rename",
        "remember",
        "set aside",
        "remove old",
    ] {
        let mut io = FakeIo::with_plain(&["game"]);
        io.fails.insert(bad, failure(bad));
        let outcome = io.job(Goal::Browser);
        let in_image = io.files.get(IMG).is_some_and(|f| f.inside == ["game"]);
        assert!(in_image || io.plain == ["game"], "{bad}");
        assert!(!io.files.contains_key(PART), "{bad}");
        let mounted = outcome == Outcome::Mounted;
        assert!(mounted || outcome == Outcome::Folder, "{bad}: {outcome:?}");
        assert_eq!(mounted, io.mounts.contains_key(PORTS_DIR), "{bad}");
        io.fails.clear();
        io.mounts.clear();
        assert_eq!(io.job(Goal::Browser), Outcome::Mounted, "{bad}");
        assert_eq!(io.img().inside, ["game"], "{bad}");
    }
}

#[test]
fn a_cut_removal_is_finished_and_only_that() {
    let old = |id| format!("{OLD_PORTS}{}", uuid_of(id));
    let mut io = FakeIo::with_image(4 * GIB, 3 * GIB);
    io.old.insert(old(0x55), vec!["half of the old folder"]);
    // Meanwhile a start without the card installed a port in the plain folder, which is a new one.
    io.plain = vec!["new port"];
    assert_eq!(io.job(Goal::Attach), Outcome::Mounted);
    assert!(io.old.is_empty());
    assert_eq!(io.plain, ["new port"]);
    // Another card's image is in: what was set aside is not in it, and stays.
    let mut other = FakeIo::with_image(4 * GIB, 3 * GIB);
    other.old.insert(old(0x99), vec!["mine"]);
    assert_eq!(other.job(Goal::Attach), Outcome::Mounted);
    assert_eq!(other.old.len(), 1);
}

#[test]
fn no_room() {
    let mut io = FakeIo {
        card_free: 300 * MIB,
        ..FakeIo::default()
    };
    assert_eq!(io.job(Goal::Browser), Outcome::Folder); // the data partition still has some
    assert!(io.steps.is_empty());
    io.data_free = 20 * MIB;
    assert_eq!(io.job(Goal::Browser), Outcome::NoRoom);
    io.port_master_in_plain = true; // it is there already
    assert_eq!(io.job(Goal::Browser), Outcome::Folder);
    // The card filled up between the look and the allocation.
    let mut full = FakeIo {
        data_free: 0,
        ..FakeIo::default()
    };
    full.fails.insert("allocate", ENOSPC);
    assert_eq!(full.job(Goal::Browser), Outcome::NoRoom);
    assert!(full.files.is_empty());
    // No drive at all.
    let job = Job {
        goal: Goal::Browser,
        ..Job::default()
    };
    let mut none = FakeIo::default();
    assert_eq!(run_job(&mut none, &job), Outcome::Folder);
    none.data_free = 0;
    assert_eq!(run_job(&mut none, &job), Outcome::NoRoom);
}

#[test]
fn an_image_is_checked_then_mounted() {
    let mut io = FakeIo::with_image(4 * GIB, 3 * GIB);
    assert_eq!(io.job(Goal::Attach), Outcome::Mounted);
    assert_eq!(io.steps, ["e2fsck -p", "mount IMG PORTS"]);
    // One this device has not seen (another device's card, a file from a computer): all of it, once.
    let mut strange = FakeIo::default();
    strange.image(4 * GIB, 3 * GIB);
    assert_eq!(strange.job(Goal::Port), Outcome::Mounted);
    let all = ["e2fsck -f -p", "remember", "mount IMG PORTS"];
    assert_eq!(strange.steps, all);
    strange.mounts.clear(); // started again
    assert_eq!(strange.job(Goal::Port), Outcome::Mounted);
    assert_eq!(strange.steps, ["e2fsck -p", "mount IMG PORTS"]);
}

#[test]
fn a_dirty_image() {
    let mut io = FakeIo::with_image(4 * GIB, 3 * GIB);
    io.fails.insert("e2fsck -p", 1); // repaired
    assert_eq!(io.job(Goal::Attach), Outcome::Mounted);
    io.mounts.clear();
    io.fails.insert("e2fsck -p", 4); // more than -p does by itself
    assert_eq!(io.job(Goal::Attach), Outcome::NeedsRepair);
    assert_eq!(io.steps, ["e2fsck -p"]);
    io.fails.insert("e2fsck -f -y", 1);
    assert_eq!(io.job(Goal::Port), Outcome::Mounted);
    let repaired = ["e2fsck -p", "e2fsck -f -y", "mount IMG PORTS"];
    assert_eq!(io.steps, repaired);
    io.fails.insert("e2fsck -f -y", 4);
    io.mounts.clear();
    assert_eq!(io.job(Goal::Browser), Outcome::Damaged);
    assert!(io.files.contains_key(IMG)); // never replaced by a new one
    assert_eq!(io.steps.last().map(String::as_str), Some("e2fsck -f -y"));
}

#[test]
fn no_image_of_ours() {
    let mut io = FakeIo::with_image(4 * GIB, 3 * GIB);
    io.img().size = GIB; // copied in part
    assert_eq!(io.job(Goal::Browser), Outcome::Damaged);
    assert!(io.steps.is_empty());
    io.img().head = vec![b'x'; 2048];
    assert_eq!(io.job(Goal::Browser), Outcome::Damaged);
    assert!(io.steps.is_empty());
    io.image(4 * GIB, 3 * GIB);
    for features in [
        (INCOMPAT | 0x20000, COMPAT, RO_COMPAT),
        // Features the kernel would run code for: fast commits, quotas.
        (INCOMPAT, COMPAT | 0x400, RO_COMPAT),
        (INCOMPAT, COMPAT, RO_COMPAT | 0x100),
    ] {
        io.img().head = superblock_with(4 * GIB, 0, 0x55, features);
        assert_eq!(io.job(Goal::Port), Outcome::Damaged, "{features:x?}");
        assert!(io.steps.is_empty()); // no program and no mount ever sees it
    }
}

#[test]
fn grows_before_port_master_only() {
    let mut io = FakeIo::with_image(4 * GIB, GIB);
    assert_eq!(io.job(Goal::Port), Outcome::Mounted);
    assert_eq!(io.img().size, 4 * GIB);
    // Mounted since boot.
    assert_eq!(io.job_with(Goal::Browser, true, false), Outcome::Mounted);
    let want = [
        "unmount PORTS",
        "e2fsck -p",
        "allocate IMG 7168",
        "e2fsck -f -p",
        "keep super",
        "resize2fs",
        "mount IMG PORTS",
    ];
    assert_eq!(io.steps, want);
    assert!(!io.texts.contains_key(SAVED_HEAD));
    let s = Ext4Super::parse(&io.img().head).expect("a superblock");
    assert_eq!(s.bytes, 7 * GIB);
}

#[test]
fn in_use_it_stays_as_it_is() {
    let mut io = FakeIo::with_image(4 * GIB, 0);
    io.fails.insert("unmount", EBUSY);
    assert_eq!(io.job_with(Goal::Browser, true, false), Outcome::Mounted);
    assert_eq!(io.steps, ["unmount PORTS"]);
}

/// Unmounted here, but a namespace still has it: e2fsck or resize2fs on it then would ruin it.
#[test]
fn no_program_touches_an_image_mounted_elsewhere() {
    for mounted in [true, false] {
        let mut io = FakeIo::with_image(4 * GIB, 0);
        io.elsewhere = true;
        assert_eq!(io.job_with(Goal::Browser, mounted, false), Outcome::Mounted);
        let steps = ["unmount PORTS", "mount IMG PORTS"];
        assert_eq!(io.steps, &steps[usize::from(!mounted)..]);
        assert_eq!(io.img().size, 4 * GIB);
    }
}

#[test]
fn a_growth_that_was_cut_is_finished() {
    let mut io = FakeIo::with_image(4 * GIB, GIB);
    io.img().size = 7 * GIB; // the file has grown, its file system has not
    assert_eq!(io.job(Goal::Browser), Outcome::Mounted);
    let want = [
        "e2fsck -p",
        "e2fsck -f -p",
        "keep super",
        "resize2fs",
        "mount IMG PORTS",
    ];
    assert_eq!(io.steps, want);
}

/// resize2fs cut between two pieces of the superblock (seen with the host's: e2fsck then gives 8 for ever).
#[test]
fn a_half_written_superblock_is_put_back() {
    let mut io = FakeIo::with_image(4 * GIB, 3 * GIB);
    let head = io.img().head.clone();
    io.texts.insert(SAVED_HEAD.into(), head);
    io.torn = true;
    assert_eq!(io.job(Goal::Attach), Outcome::NeedsRepair);
    assert_eq!(io.job(Goal::Port), Outcome::Mounted);
    let want = [
        "e2fsck -p",
        "e2fsck -f -y",
        "super back",
        "e2fsck -f -y",
        "mount IMG PORTS",
    ];
    assert_eq!(io.steps, want);
    // Another image's is never written into this one.
    io.torn = true;
    io.mounts.clear();
    let others = superblock(4 * GIB, 3 * GIB, 0x66);
    io.texts.insert(SAVED_HEAD.into(), others);
    assert_eq!(io.job(Goal::Port), Outcome::Damaged);
}

#[test]
fn a_failed_growth_still_starts() {
    for (bad, how) in [("allocate", ENOSPC), ("resize2fs", 1)] {
        let mut io = FakeIo::with_image(4 * GIB, GIB);
        io.fails.insert(bad, how);
        assert_eq!(io.job(Goal::Browser), Outcome::Mounted, "{bad}");
        let last = io.steps.last().map(String::as_str);
        assert_eq!(last, Some("mount IMG PORTS"), "{bad}");
    }
}
