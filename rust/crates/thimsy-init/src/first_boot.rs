// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! first-boot: the boot disk's first-boot work: random GPT GUIDs, the games partition (GPT entry 6) and the info
//! entry's retirement. D60firstboot runs it on every boot.
//!
//! The written image has entries 1 to 5 (IMPLEMENTATION E.6, decisions I39, OA-2): uboot, boot, root, data and info, a
//! FAT that Android's vold mounts so a fresh card is not offered for formatting, which also holds the device's firmware
//! pack (DEVICE-CATALOG.md 6.1; 64 MiB on RK3566, 744 to 808 MiB, so games starts at 810 MiB; 1 MiB on QEMU, games at
//! 747 MiB; 512 MiB later in the layouts for test cards). Nothing here depends on info's size: games starts from the
//! last entry's end, whatever it is. On the boot disk only, and never on an eMMC (decision I40):
//!
//! - R. replaces the image's pinned GPT GUIDs with random ones (OA-9). The image's are name-based (version 5) and the
//!   same on every card written from it, so two such cards in one device share root=PARTUUID=. The disk GUID (sfdisk
//!   --disk-id) and the unique GUID of each image entry that is still version 5 (sfdisk --part-uuid) get a version 4
//!   GUID from the kernel, one write each, before anything else is written; a card the installer wrote already has
//!   random ones and is left as it is;
//! - 0\. moves the backup GPT to the end of the card if the image left it at the image's end (sfdisk --relocate
//!   gpt-bak-std);
//! - 1\. creates entry 6 over the free space from GAP_MIB after the last entry, typed Linux reserved and named "games",
//!   and has the kernel add that one partition (partx), so the drive is made and used at the first start
//!   (CU-FIRST-BOOT-5);
//! - 2\. makes exFAT on it (label THIMSY) and copies the pack-in games onto it (FEATURE-GAPS E-25, CU-W40-D9b-1):
//!   /usr/share/thimsy/pack-ins' ROMs/ and ES-DE/; or, in a system whose programs are files on the games drive, those
//!   programs and the games, which come behind the image's partitions, in the place this drive gets (`bundle`);
//! - 3\. retypes it Microsoft basic data, and then writes Nano's box art index for the pack-in games (`packins`), when
//!   Nano has none yet: only after the retype is this format, and so its serial, the drive's last;
//! - 4\. retypes entry 5, info, Linux reserved: games is now the card's one entry vold mounts, as the plan wants (8.2),
//!   and info's FAT stays as it is under it.
//!
//! At no moment is there a basic-data entry without a filesystem: Android's vold would offer to format the card, and
//! Windows would offer to format the partition. Each step is safe to repeat after a power cut: the state is read from
//! the GPT on every run, and an entry 6 that is still Linux reserved and named games is ours and not finished, so it is
//! formatted (again), unless a library on FAT or ext4 lies there (below).
//!
//! The kernel is told of the new partition only (`kernel_has`). It keeps its list of the others as it read them at
//! boot, which is still right but for their types and GUIDs: thimsy-session reads those from the disk's GPT, and the
//! new GUIDs reach the kernel's partition list (PARTUUID= in uevents) at the next boot. Nothing needs them before:
//! U-Boot reads entry 3's GUID for root=PARTUUID= on every boot (boot.cmd), QEMU boots root=/dev/vda3, there is no
//! fstab, and S00base has already recorded the boot disk in /run/thimsy/bootdisk.
//!
//! A re-written card (device-safety-2): the PC installer leaves a library that is on the card alone, and so does an
//! image without programs, which ends 1 MiB before games (genimage.cfg's size): its exFAT is still there, boot region
//! and all. (One with programs, written by another program, lies over it, linux/docs/programs.md 2.) Before step 1, if
//! the region at the start holds a complete exFAT (whatever its label: the user may have renamed the library), entry 6
//! is created over its extent, typed basic data at once, and nothing is formatted. That is one sfdisk write, so a power
//! cut leaves either no entry 6 (adopted at the next boot) or the adopted one. When the region can't be read, nothing
//! is done until the next boot: a read error never formats.
//!
//! A library on FAT or ext4 is kept too: the player formatted the games drive on a PC (Windows proposes FAT32 up to
//! 32 GB). That is looked at just before the format, whoever made the reserved entry 6, so it also holds for a card an
//! older installer wrote, which left such a drive under a reserved entry: the entry is only retyped. The installer
//! makes the same tests now, in its sdcard.rs, and types the entry basic data itself: change both together. This
//! program makes nothing but exFAT, so a FAT or ext4 there is never its own unfinished work. Step 1 looks too: over
//! such a library entry 6 reaches the last usable sector, as the installer's does, and not only the last whole MiB,
//! where sfdisk ends an entry without a size: the kernel does not mount an ext4 that is longer than its partition.
//! Anything else there (no filesystem thimsy-session mounts, or an exFAT whose format was cut) is formatted as on a
//! first boot.
//!
//! thimsy-update saves this table too. It reads the state as this program does (whether the first start is done) and
//! writes nothing before these steps are done: a step added here must be added there.
//!
//! An entry 6 of any other type or name is the user's and is left alone, and info then stays as it is.

mod bundle;
pub(crate) mod filesystem;
mod packins;
mod system;
pub(crate) mod table;

use std::ffi::OsStr;
use std::path::{Path, PathBuf};

pub use system::{Call, System, Tools};

use crate::Root;
use crate::disk::partition_name;
use crate::values::first_line;
use filesystem::TooShort;
use table::{Table, is_pinned, is_random};

const TAG: &str = "D60firstboot";
/// GPT types: Linux reserved and Microsoft basic data.
const RESERVED: &str = "8da63339-0007-60c0-c436-083ac8230908";
const BASIC_DATA: &str = "ebd0a0a2-b9e5-4433-87c0-68b6b72699c7";
/// The entries (E.6; gpt_check.py's INFO_INDEX and GAMES_INDEX).
const INFO_ENTRY: u32 = 5;
const GAMES_ENTRY: u32 = 6;
/// games starts so much after the 1 MiB boundary that ends the last entry; the image ends 1 MiB after that boundary
/// (E.6; gpt_check.py's GAMES_GAP_MIB).
const GAP_MIB: i64 = 2;

/// The setup wizard's "Configuring Thimsy..." page tails this (parity-01): one user-facing line per step, as Android's
/// page tails setup.sh's step lines. Root's, 0644, in the breadcrumbs' folder; /run is tmpfs, so each boot starts
/// empty. Nano only reads it.
const SETUP_LOG: &str = "/run/thimsy/boot/setup.log";
/// This, the probe file and the seed mount point are in boot/, root's own folder (0755, S00base's mount_base), not in
/// /run/thimsy itself, which Nano's user may write (1775; CU-REVIEW-48, what CU-REVIEW-2 left). They are made and
/// removed as this runs, beside Nano, so they cannot be made before Nano runs and kept: a name nano made first there
/// was a lock that never opened ("already running", and the games partition was never made), a probe file dd wrote the
/// disk's bytes through, or a seed folder the new drive was mounted on and the pack-in games copied into, wherever the
/// link led. In boot/ nano can make none of them.
const LOCK: &str = "/run/thimsy/boot/firstboot.lock";
const PROBE: &str = "/run/thimsy/boot/firstboot.probe";
/// Made by "D60firstboot stop", which rcK calls while the lock is there: only a copy of the programs listens (`bundle`).
const STOP: &str = "/run/thimsy/boot/firstboot.stop";
/// The kernel's random GUIDs: a new one on every read.
const RANDOM_GUID: &str = "/proc/sys/kernel/random/uuid";

const READY: &str = "The games drive is ready.";
const AFTER_A_RESTART: &str = "The games drive will be ready after a restart.";

/// /etc/thimsy/init.conf's part in this, which D60firstboot hands on.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Settings {
    pub games_name: String,
    pub games_label: String,
    /// The least free space worth a partition
    pub games_min_mib: i64,
    pub info_name: String,
    /// How long the new drive may stay in use after the copy, in seconds
    pub seed_wait: u32,
}

impl Settings {
    /// From the environment, by `get`. An error names the variable that is missing or cannot be meant: this never works
    /// with a value of its own.
    pub fn from_variables(get: impl Fn(&str) -> Option<String>) -> Result<Self, &'static str> {
        // What an entry's name and sfdisk's input can hold as it stands.
        let name = |variable| {
            let plain = |c: char| c.is_ascii_graphic() && !matches!(c, '"' | '\\' | ',');
            get(variable)
                .filter(|text| !text.is_empty() && text.len() <= 36 && text.chars().all(plain))
                .ok_or(variable)
        };
        let number = |variable, most: u32| {
            get(variable)
                .and_then(|text| text.parse::<u32>().ok())
                .filter(|n| *n <= most)
                .ok_or(variable)
        };
        Ok(Self {
            games_name: name("THIMSY_GAMES_NAME")?,
            games_label: name("THIMSY_GAMES_LABEL")?,
            games_min_mib: number("THIMSY_GAMES_MIN_MIB", 1 << 20)?.into(),
            info_name: name("THIMSY_INFO_NAME")?,
            seed_wait: number("THIMSY_SEED_WAIT_S", 3600)?,
        })
    }
}

/// A step went wrong, and what is to be said of it has been.
#[derive(Debug, PartialEq, Eq)]
pub struct Failed;

type Done = Result<(), Failed>;

/// The whole work, alone at it. False when it is not finished and an error of the boot.
pub fn run(root: &Root, settings: &Settings, system: &mut dyn System) -> bool {
    for folder in ["/run/thimsy/log", "/run/thimsy/boot"] {
        let _ = std::fs::create_dir_all(root.path(folder));
    }
    // rcK waits for this to go (10 s at most) before it ends every program.
    let lock = root.path(LOCK);
    system.change(&lock);
    if std::fs::create_dir(&lock).is_err() {
        root.log(TAG, "already running");
        return true;
    }
    let _ = std::fs::remove_file(root.path(STOP));
    let done = work(root, settings, system);
    for file in [PROBE, STOP] {
        let _ = std::fs::remove_file(root.path(file));
    }
    let _ = std::fs::remove_dir(&lock);
    done.is_ok()
}

fn work(root: &Root, settings: &Settings, system: &mut dyn System) -> Done {
    let Some(disk) = root.boot_disk() else {
        root.log(TAG, "boot disk unknown: nothing done");
        return Ok(());
    };
    if root.is_emmc(&disk) {
        root.log(TAG, &format!("boot disk {disk} is an eMMC: nothing done"));
        return Ok(());
    }
    let device = root.path("/dev").join(&disk);
    let Some(table) = read_table(system, &device) else {
        root.warn(TAG, &format!("no GPT readable on {disk}"));
        return Err(Failed);
    };
    let mut card = Card {
        root,
        settings,
        system,
        part: partition_name(&disk, GAMES_ENTRY),
        disk,
        device,
        table,
        seed_is_mounted: false,
    };
    card.work()
}

fn read_table(system: &mut dyn System, device: &Path) -> Option<Table> {
    let dump = system.run(Call::new("sfdisk", [OsStr::new("--dump"), device.as_ref()]))?;
    Table::parse(&dump)
}

/// The boot disk and its table, as last read.
struct Card<'a> {
    root: &'a Root,
    settings: &'a Settings,
    system: &'a mut dyn System,
    disk: String,
    /// Its node
    device: PathBuf,
    /// The kernel's name of entry 6
    part: String,
    table: Table,
    /// The new drive could not be unmounted after the copy
    seed_is_mounted: bool,
}

enum Created {
    /// Linux reserved, to be formatted
    New,
    /// Over a library that was there
    Adopted,
    NoRoom,
    /// The place could not be read: no entry was made
    Unreadable,
}

/// What may lie where games begins.
enum Library {
    /// Its length in the disk's sectors, and its label
    ExFat(i64, String),
    /// A FAT or an ext4
    Other,
    None,
}

impl Card<'_> {
    fn log(&self, message: &str) {
        self.root.log(TAG, message);
    }

    fn warn(&self, message: &str) {
        self.root.warn(TAG, message);
    }

    /// One line of the wizard's setup log. Never fails the work: a full /run leaves the page with only its starting and
    /// complete lines, as Android's with no log.
    fn setup_step(&mut self, text: &str) {
        let path = self.root.path(SETUP_LOG);
        self.system.change(&path);
        system::append(&path, format!("{text}\n").as_bytes());
    }

    fn work(&mut self) -> Done {
        self.make_guids_random()?;
        if self.table.entry(GAMES_ENTRY).is_none() {
            match self.create_entry() {
                Some(Created::New) => {}
                Some(Created::Adopted) => {
                    let part = self.part.clone();
                    self.warn(&format!(
                        "games partition {part} re-adopted: the library is kept"
                    ));
                    if self.kernel_has() {
                        self.announce();
                        self.setup_step(READY);
                    } else {
                        self.not_yet();
                    }
                    return self.retire_info();
                }
                Some(Created::NoRoom) => return Ok(()),
                Some(Created::Unreadable) => return Err(Failed),
                None => {
                    self.warn(&format!("creating entry {GAMES_ENTRY} failed"));
                    return Err(Failed);
                }
            }
        }
        let Some(games) = self.table.entry(GAMES_ENTRY).cloned() else {
            return Err(Failed);
        };
        let is_ours = games.name == self.settings.games_name.as_bytes();
        if games.kind == BASIC_DATA {
            self.setup_step(READY);
            self.log(&format!("entry {GAMES_ENTRY} is basic data: games is done"));
            if is_ours {
                self.recover_index();
            }
            return self.retire_info();
        }
        if games.kind != RESERVED || !is_ours {
            let name = thimsy_base::show(&games.name);
            self.log(&format!(
                "entry {GAMES_ENTRY} is not Thimsy's ({}, \"{name}\"): left alone",
                games.kind
            ));
            return Ok(());
        }
        match self.other_library(games.start) {
            Ok(Some(what)) => self.keep_other(what, games.start)?,
            Ok(None) => self.format_and_retype()?,
            Err(TooShort) => {
                self.warn(&format!(
                    "could not read {} at sector {}: entry {GAMES_ENTRY} not formatted, trying again at the next boot",
                    self.disk, games.start
                ));
                return Err(Failed);
            }
        }
        self.read_table().ok_or(Failed)?;
        self.retire_info()
    }

    // ---- the table ----

    fn read_table(&mut self) -> Option<()> {
        self.table = read_table(self.system, &self.device)?;
        Some(())
    }

    /// One sfdisk write to the boot disk. sfdisk's own way to tell the kernel is a re-read of the whole table
    /// (BLKRRPART), which the kernel refuses (EBUSY) while a partition of the disk is in use, as root and /storage
    /// always are here. So it is told not to try, which also saves the quarter of a second and the two syncs of every
    /// filesystem it spends on it; the write itself is still flushed to the card before sfdisk ends (fsync).
    fn write_table<S: AsRef<OsStr>>(&mut self, args: &[S], input: &str) -> bool {
        let args =
            std::iter::once(OsStr::new("--no-tell-kernel")).chain(args.iter().map(AsRef::as_ref));
        let call = Call::new("sfdisk", args).with_input(input.as_bytes());
        self.system.run(call).is_some()
    }

    fn set_type(&mut self, entry: u32, kind: &str) -> bool {
        let device = self.device.clone();
        let done = self.write_table(
            &[
                OsStr::new("--part-type"),
                device.as_ref(),
                entry.to_string().as_ref(),
                kind.as_ref(),
            ],
            "",
        );
        if !done {
            self.warn(&format!("retyping entry {entry} failed"));
        }
        done
    }

    fn sync(&mut self) -> Done {
        let done = self.system.run(Call::new::<&str>("sync", []));
        done.map(drop).ok_or(Failed)
    }

    /// The image's own entries whose GUIDs are still its.
    fn pinned(&self) -> Vec<u32> {
        let names = ["uboot", "boot", "root", "data", &self.settings.info_name];
        let is_image = |name: &[u8]| names.iter().any(|image| image.as_bytes() == name);
        self.table
            .entries
            .iter()
            .filter(|entry| is_pinned(&entry.guid) && is_image(&entry.name))
            .map(|entry| entry.number)
            .collect()
    }

    /// Step R. An error only when the table can no longer be read: when some of the image's GUIDs are left, the next
    /// boot tries again, and the other steps still run.
    fn make_guids_random(&mut self) -> Done {
        let pinned = self.pinned();
        let disk = self.disk.clone();
        let is_disk_pinned = is_pinned(&self.table.guid);
        if pinned.is_empty() && !is_disk_pinned {
            return Ok(());
        }
        self.log(&format!(
            "replacing the image's GPT GUIDs on {disk} with random ones"
        ));
        let mut used: Vec<_> = self.table.entries.iter().map(|e| e.guid.clone()).collect();
        used.push(self.table.guid.clone());
        let device = self.device.clone();
        if is_disk_pinned && let Some(new) = self.new_guid(&mut used) {
            let args = [OsStr::new("--disk-id"), device.as_ref(), new.as_ref()];
            if !self.write_table(&args, "") {
                self.warn("sfdisk --disk-id failed");
            }
        }
        for number in pinned {
            let Some(new) = self.new_guid(&mut used) else {
                continue;
            };
            let number = number.to_string();
            let args = [
                OsStr::new("--part-uuid"),
                device.as_ref(),
                number.as_ref(),
                new.as_ref(),
            ];
            if !self.write_table(&args, "") {
                self.warn(&format!("sfdisk --part-uuid {number} failed"));
            }
        }
        let _ = self.sync();
        self.read_table().ok_or(Failed)?;
        self.warn(&if self.pinned().is_empty() && !is_pinned(&self.table.guid) {
            format!(
                "the GPT GUIDs of {disk} are random now (the kernel lists them from the next boot)"
            )
        } else {
            format!(
                "some of the image's GPT GUIDs are still on {disk}; trying again at the next boot"
            )
        });
        Ok(())
    }

    /// A random GUID from the kernel, refused unless it is one, and not on the disk already.
    fn new_guid(&self, used: &mut Vec<String>) -> Option<String> {
        let source = self.root.path(RANDOM_GUID);
        let read = first_line(&source).unwrap_or_default();
        let guid = String::from_utf8_lossy(&read).to_ascii_lowercase();
        if !is_random(&guid) {
            self.warn(&format!(
                "no random GUID from {} (\"{guid}\")",
                source.display()
            ));
            return None;
        }
        if used.contains(&guid) {
            self.warn(&format!(
                "the kernel's random GUID {guid} is already on {}",
                self.disk
            ));
            return None;
        }
        used.push(guid.clone());
        Some(guid)
    }

    /// Steps 0 and 1. None on an error.
    fn create_entry(&mut self) -> Option<Created> {
        let mib = self.table.mib();
        let total = first_line(&self.root.block(&self.disk).join("size"))
            .and_then(|text| std::str::from_utf8(&text).ok()?.parse::<i64>().ok())
            .map_or(0, |size| size / (self.table.sector / 512));
        if total - self.table.last > mib {
            self.log(&format!(
                "moving the backup GPT to the end of {}",
                self.disk
            ));
            let device = self.device.clone();
            let args = [
                OsStr::new("--relocate"),
                OsStr::new("gpt-bak-std"),
                device.as_ref(),
            ];
            self.write_table(&args, "").then_some(())?;
            self.read_table()?;
        }
        let start = (self.table.used() + mib - 1) / mib * mib + GAP_MIB * mib;
        let room = self.table.last + 1 - start;
        let free = room / mib;
        let least = self.settings.games_min_mib;
        if free < least {
            self.warn(&format!(
                "only {free} MiB free on {}: no games partition",
                self.disk
            ));
            return Some(Created::NoRoom);
        }
        let Ok(library) = self.library(start, room) else {
            self.warn(&format!(
                "could not read {} at sector {start}: entry {GAMES_ENTRY} not created, trying again at the next boot",
                self.disk
            ));
            return Some(Created::Unreadable);
        };
        let name = &self.settings.games_name;
        let (entry, created) = match library {
            Library::ExFat(sectors, label) => {
                let what = if label.is_empty() {
                    "an exFAT without a label".to_owned()
                } else if label == self.settings.games_label {
                    format!("exFAT {label}")
                } else {
                    format!("an exFAT labelled \"{label}\"")
                };
                self.warn(&format!(
                    "{what} found at sector {start}: re-adopting it as entry {GAMES_ENTRY} ({sectors} sectors, basic data), \
                     not formatting"
                ));
                if sectors / mib < least {
                    self.warn(&format!(
                        "the adopted exFAT is under {least} MiB; it is kept as it is"
                    ));
                }
                let entry =
                    format!("start={start}, size={sectors}, type={BASIC_DATA}, name=\"{name}\"\n");
                (entry, Created::Adopted)
            }
            other => {
                self.log(&format!(
                    "creating entry {GAMES_ENTRY} at sector {start} ({free} MiB), Linux reserved"
                ));
                // A FAT or ext4 (keep_other retypes the entry): give it every sector its filesystem can have.
                let size = if let Library::Other = other {
                    format!(" size={room},")
                } else {
                    String::new()
                };
                let entry = format!("start={start},{size} type={RESERVED}, name=\"{name}\"\n");
                (entry, Created::New)
            }
        };
        // --force: the disk is in use (root and /storage are mounted), which sfdisk refuses otherwise.
        let number = GAMES_ENTRY.to_string();
        let device = self.device.clone();
        let args = [
            OsStr::new("--force"),
            OsStr::new("-N"),
            number.as_ref(),
            device.as_ref(),
        ];
        self.write_table(&args, &entry).then_some(())?;
        let _ = self.sync();
        self.read_table()?;
        self.table.entry(GAMES_ENTRY)?;
        Some(created)
    }

    // ---- what is on the disk ----

    /// `count` blocks of 512 bytes of `node` from the byte `offset` on, a multiple of 512. Fewer where it ends.
    fn read_blocks(&mut self, node: &Path, offset: i64, count: i64) -> Result<Vec<u8>, TooShort> {
        let probe = self.root.path(PROBE);
        let _ = std::fs::remove_file(&probe);
        let assign = |name: &str, path: &Path| {
            let mut arg = std::ffi::OsString::from(name);
            arg.push(path);
            arg
        };
        let args = [
            assign("if=", node),
            assign("of=", &probe),
            "bs=512".into(),
            format!("skip={}", offset / 512).into(),
            format!("count={count}").into(),
        ];
        let done = self.system.run(Call::new("dd", args).without_log());
        let bytes = std::fs::read(&probe).unwrap_or_default();
        let _ = std::fs::remove_file(&probe);
        if done.is_none() || bytes.is_empty() {
            return Err(TooShort);
        }
        Ok(bytes)
    }

    /// What lies at the sector `start`, with `room` sectors to the end of the card.
    fn library(&mut self, start: i64, room: i64) -> Result<Library, TooShort> {
        if let Some((sectors, label)) = self.exfat_library(start)? {
            if sectors > room {
                self.warn(&format!(
                    "the old library's exFAT runs past the card ({sectors} > {room} sectors): entry {GAMES_ENTRY} ends at \
                     the card's end"
                ));
            }
            return Ok(Library::ExFat(sectors.min(room), label));
        }
        let other = self.other_library(start)?;
        Ok(other.map_or(Library::None, |_| Library::Other))
    }

    /// The length in the disk's sectors and the label of a complete exFAT at the sector `start`: its boot sector is one
    /// (the name, 55 AA, sane shifts and lengths) and the first cluster of its root directory has the allocation
    /// bitmap's and the up-case table's entries. None when none is there, or one whose format was cut before its root
    /// directory.
    fn exfat_library(&mut self, start: i64) -> Result<Option<(i64, String)>, TooShort> {
        let node = self.device.clone();
        let at = start * self.table.sector;
        let Some(exfat) = filesystem::exfat(&self.read_blocks(&node, at, 1)?)? else {
            return Ok(None);
        };
        // The first cluster of the root directory, at most 4 KiB of it. A place past every disk's end reads as nothing.
        let root = i64::try_from(exfat.root << exfat.shift)
            .ok()
            .and_then(|offset| at.checked_add(offset))
            .ok_or(TooShort)?;
        let blocks = exfat.cluster.min(4096) as i64 / 512;
        let Some(label) = filesystem::exfat_label(&self.read_blocks(&node, root, blocks)?)? else {
            return Ok(None);
        };
        let bytes = u128::from(exfat.length) << exfat.shift;
        let sectors = i64::try_from(bytes / self.table.sector as u128).unwrap_or(i64::MAX);
        Ok(Some((sectors, label)))
    }

    fn other_library(&mut self, start: i64) -> Result<Option<&'static str>, TooShort> {
        let node = self.device.clone();
        let blocks = self.read_blocks(&node, start * self.table.sector, 4)?;
        filesystem::other(&blocks)
    }

    // ---- the games drive ----

    /// Whether the kernel has entry 6 where the table has it. partx reads entry 6 from the GPT and has the kernel add
    /// that one partition (BLKPG), which it does with others of the disk mounted; the device node is there when partx
    /// ends. A partition 6 that the kernel already has is taken only at the table's start: one left from another table
    /// would have mkfs or a mount write somewhere else on the card.
    fn kernel_has(&mut self) -> bool {
        let node = self.root.path("/dev").join(&self.part);
        if !node.exists() {
            let number = GAMES_ENTRY.to_string();
            let args = [
                OsStr::new("--add"),
                OsStr::new("--nr"),
                number.as_ref(),
                self.device.as_ref(),
            ];
            if self.system.run(Call::new("partx", args)).is_none() {
                self.log(&format!(
                    "partx could not add entry {GAMES_ENTRY} of {}",
                    self.disk
                ));
            }
        }
        let start = first_line(&self.root.block(&self.part).join("start")).unwrap_or_default();
        let want = self.table.entry(GAMES_ENTRY).map(|games| {
            let blocks = games.start * (self.table.sector / 512);
            blocks.to_string().into_bytes()
        });
        node.exists() && want == Some(start)
    }

    /// The drive waits for the next start, which reads the whole table.
    fn not_yet(&mut self) {
        self.setup_step(AFTER_A_RESTART);
        self.warn(&format!(
            "the kernel has no {} for entry {GAMES_ENTRY} yet; finishing at the next boot",
            self.part
        ));
    }

    /// The kernel sent "add" when it was told of the partition, before it had a filesystem or its final type; ask it to
    /// announce the partition again for thimsy-session.
    fn announce(&mut self) {
        let uevent = self.root.block(&self.part).join("uevent");
        self.system.change(&uevent);
        let _ = std::fs::write(uevent, "change\n");
    }

    /// A new exFAT on entry 6.
    fn make_exfat(&mut self) -> Done {
        let label = self.settings.games_label.clone();
        let node = self.root.path("/dev").join(&self.part);
        let args = [OsStr::new("-L"), label.as_ref(), node.as_ref()];
        if self.system.run(Call::new("mkfs.exfat", args)).is_none() {
            self.warn(&format!("mkfs.exfat failed on {}", self.part));
            return Err(Failed);
        }
        self.sync()
    }

    /// Steps 2 and 3.
    fn format_and_retype(&mut self) -> Done {
        let part = self.part.clone();
        if !self.kernel_has() {
            self.not_yet();
            return Ok(());
        }
        self.setup_step("Preparing the games drive.");
        let label = &self.settings.games_label;
        self.log(&format!("making exFAT {label} on {part}"));
        self.make_exfat()?;
        let (seeded, what) = if self.root.path(bundle::PROGRAMS).is_file() {
            (self.seed_bundle()?, "programs and games")
        } else {
            (self.seed(), "pack-in games")
        };
        if seeded == packins::Seeded::Partly {
            self.warn(&format!(
                "the games drive on {part} is used without all of the {what}"
            ));
        }
        // The serial for Nano's index is read now, while nothing else has the partition: the retype makes the kernel
        // announce it.
        let owed = if seeded == packins::Seeded::All {
            self.owe_index()
        } else {
            None
        };
        self.log(&format!("retyping entry {GAMES_ENTRY} basic data"));
        if !self.set_type(GAMES_ENTRY, BASIC_DATA) {
            return Err(Failed);
        }
        self.sync()?;
        // Only now, with the retype on the card, is this format the drive's last and its serial the drive's.
        if let Some(id) = owed {
            self.pay_index(&id);
        }
        if self.seed_is_mounted {
            // rcK unmounts it; the next start finds it finished and uses it.
            self.setup_step(AFTER_A_RESTART);
            self.warn(&format!(
                "games partition {part} is finished but still in use; it is used from the next boot"
            ));
            return Ok(());
        }
        self.announce();
        self.setup_step(READY);
        self.warn(&format!("games partition {part} ready"));
        Ok(())
    }

    /// Entry 6 is over a FAT or ext4: the player's library. It becomes the games drive as it is, by its type alone: one
    /// sfdisk write, so a power cut leaves it to be looked at again.
    fn keep_other(&mut self, what: &str, start: i64) -> Done {
        let part = self.part.clone();
        self.warn(&format!(
            "{what} found at sector {start}: keeping it as entry {GAMES_ENTRY} (basic data), not formatting"
        ));
        if !self.set_type(GAMES_ENTRY, BASIC_DATA) {
            return Err(Failed);
        }
        self.sync()?;
        if !self.kernel_has() {
            self.not_yet();
            return Ok(());
        }
        self.announce();
        self.setup_step(READY);
        self.warn(&format!(
            "games partition {part} ready: the library is kept"
        ));
        Ok(())
    }

    /// Step 4: once games (entry 6) is Thimsy's and basic data, info (entry 5, basic data and named info) is retyped
    /// Linux reserved. Anything else at entry 5 is left alone.
    fn retire_info(&mut self) -> Done {
        let has = |number, name: &str| {
            self.table
                .entry(number)
                .is_some_and(|entry| entry.kind == BASIC_DATA && entry.name == name.as_bytes())
        };
        let name = &self.settings.info_name;
        if !has(GAMES_ENTRY, &self.settings.games_name) || !has(INFO_ENTRY, name) {
            return Ok(());
        }
        self.log(&format!(
            "retyping entry {INFO_ENTRY} ({name}) Linux reserved: games is ready"
        ));
        if !self.set_type(INFO_ENTRY, RESERVED) {
            return Err(Failed);
        }
        self.sync()
    }
}
