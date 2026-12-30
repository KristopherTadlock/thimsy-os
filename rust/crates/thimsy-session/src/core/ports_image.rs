// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! PortMaster's file system (OA-55 Q22; docs/linux/DECISIONS.md CU-PORTS-IMAGE; linux/docs/session.md, "The ports'
//! image file"): an ext4 image file on the drive that holds the games,
//!
//!   <drive>/Thimsy/PortMaster.img    mounted at /storage/ports
//!
//! because exFAT and FAT keep neither the links nor the execute bits ports need, and the data partition, where
//! /storage/ports is a plain folder otherwise, has 128 MiB. That is less than [`FOLDER_NEEDS`], so without a card to
//! put the image on PortMaster does not start (NoRoom), and the folder serves only what is in it already.
//!
//! How the image is laid out. exFAT allocates gigabytes at once (fallocate marks clusters, it writes nothing), but it
//! keeps one "valid length" for a file: the first write past it writes zeros over the whole gap before it, with the
//! file locked. An ext4 file system made the usual way writes at its end and in its middle (backup superblocks, the
//! journal, folders spread over the groups), which would write the whole image once. So this one is filled from the
//! front:
//!   - one flex group for the whole image (-G), so every inode and folder is at the front and the block allocator,
//!     which starts at the inode's flex group, goes up from there;
//!   - no backup superblocks (sparse_super2 with none) and the journal beside the other metadata (packed_meta_blocks);
//!   - mounted with mb_optimize_scan=0 (the allocator then takes the next group, not any fitting one).
//!
//! It is made as a sparse file in memory, and only its blocks that hold something are written to the card.
//! sparse_super2 cannot grow while it is mounted, so the image grows before PortMaster starts, never while it runs.
//!
//! This file has the rules and the order of the steps, through [`PortsIo`]; io/ports_image.rs is the device's, and
//! modules/ports_image.rs says when they run.

use thimsy_base::json::{self, Value};
use thimsy_base::show;
use thimsy_base::sys::{EFBIG, EIO, ENOSPC, strerror};

pub const PORTS_DIR: &str = "/storage/ports";
pub const DATA_DIR: &str = "/storage";
/// These three on the drive
pub const IMAGE_DIR: &str = "Thimsy";
pub const IMAGE_NAME: &str = "Thimsy/PortMaster.img";
/// The image until it is complete
pub const NEW_IMAGE_NAME: &str = "Thimsy/PortMaster.img.new";
/// The old plain folder once everything in it is in the image, with the image's UUID after it, until it is removed. It
/// gets this name in one step, so a folder that is used again (a start without the card) is a new one, which no later
/// removal takes.
pub const OLD_PORTS: &str = "/storage/.ports-moved-";
/// The images this device made or has checked in full, one UUID a line (nano's config folder, which no launch sees).
pub const KNOWN_IMAGES: &str = "/storage/.config/thimsy/ports-images";
/// The image's superblock while resize2fs runs. That writes it in pieces, and the image has no backup of it: one cut
/// between two pieces no e2fsck opens again.
pub const SAVED_HEAD: &str = "/storage/.config/thimsy/ports-image-head";
/// Root's own (mode 0700): the new file system before it is written out, and the image while it is filled.
pub const WORK_DIR: &str = "/run/thimsy-ports";
pub const LABEL: &str = "ThimsyPorts";

pub const MIB: u64 = 1024 * 1024;
pub const GIB: u64 = 1024 * MIB;
/// The free room PortMaster starts with where the card has it. Allocating it costs nothing on exFAT, and PortMaster
/// does not look for room before an install.
pub const WANT_FREE: u64 = 4 * GIB;
/// FAT writes zeros over everything a file is given (about a minute for each GB on a card), and holds no file of 4 GB.
pub const WANT_FREE_FAT: u64 = GIB;
pub const MAX_FILE_FAT: u64 = 4 * GIB - 64 * MIB;
/// Never more than this share of what the card and the image have free together: the games come first.
const SHARE: u64 = 4;
/// PortMaster (60 MB), its pictures (95 MB) and a few small ports
pub const MIN_IMAGE: u64 = 512 * MIB;
pub const LEAVE_ON_CARD: u64 = 256 * MIB;
/// Sizes are multiples of it.
const STEP: u64 = 64 * MIB;
/// Growing by less is not worth the check it needs.
const MIN_GROW: u64 = 256 * MIB;
/// What the plain folder needs for PortMaster to start there
const FOLDER_NEEDS: u64 = 160 * MIB;

// ---- The drives -----------------------------------------------------------------------------------------------------

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Drive {
    pub id: Vec<u8>,
    /// /storage/<id>
    pub path: Vec<u8>,
    pub fs: Vec<u8>,
    pub boot_disk: bool,
    pub writable: bool,
}

impl Drive {
    pub fn image(&self) -> Vec<u8> {
        self.at(IMAGE_NAME)
    }

    fn at(&self, name: &str) -> Vec<u8> {
        [&self.path[..], b"/", name.as_bytes()].concat()
    }
}

/// The mounted drives of volumes.json.
pub fn parse_drives(volumes_json: &[u8]) -> Vec<Drive> {
    let root = json::parse(volumes_json, Default::default()).unwrap_or_default();
    let list = match &root {
        Value::Array(_) => &root,
        root => &root["volumes"],
    };
    let drive = |volume: &Value| {
        let text = |name: &str| volume[name].as_bytes().unwrap_or_default().to_vec();
        let drive = Drive {
            id: text("id"),
            path: text("path"),
            fs: text("fs"),
            boot_disk: volume["boot_disk"].as_bool(false),
            writable: !volume["read_only"].as_bool(false),
        };
        let there = text("state") == b"mounted" && !drive.id.is_empty() && !drive.path.is_empty();
        there.then_some(drive)
    };
    list.elements().iter().filter_map(drive).collect()
}

/// The drive whose image is used, or gets one: of those that have an image (true) the one for the emulators' files
/// (`emulators_card`, its id), else the boot card's, else the first; without an image anywhere the same choice among
/// all of them. None when no writable drive is there.
pub fn choose_drive<'a>(
    drives: &'a [Drive],
    emulators_card: &[u8],
    has_image: impl Fn(&Drive) -> bool,
) -> Option<(&'a Drive, bool)> {
    let score = |drive: &&Drive| {
        if !emulators_card.is_empty() && drive.id == emulators_card {
            2
        } else {
            i32::from(drive.boot_disk)
        }
    };
    // Backwards: of equal ones max_by_key takes the last.
    let writable = || drives.iter().rev().filter(|drive| drive.writable);
    let with_image = writable().filter(|d| has_image(d)).max_by_key(score);
    with_image
        .map(|drive| (drive, true))
        .or_else(|| Some((writable().max_by_key(score)?, false)))
}

/// The drive's path of an image file's path.
pub fn drive_of_image(image: &[u8]) -> Option<&[u8]> {
    let drive = image.strip_suffix(IMAGE_NAME.as_bytes())?;
    drive.strip_suffix(b"/").filter(|path| !path.is_empty())
}

// ---- Sizes ----------------------------------------------------------------------------------------------------------

fn is_fat(fs: &[u8]) -> bool {
    fs == b"vfat"
}

fn want_free(fs: &[u8], free_together: u64) -> u64 {
    let most = if is_fat(fs) { WANT_FREE_FAT } else { WANT_FREE };
    most.min(free_together / SHARE)
}

fn round_down(size: u64) -> u64 {
    size / STEP * STEP
}

/// A new image's size on a drive with `card_free` bytes free. None: no room for one.
pub fn new_image_size(fs: &[u8], card_free: u64) -> Option<u64> {
    let size = round_down(want_free(fs, card_free)).max(MIN_IMAGE);
    (card_free >= MIN_IMAGE + LEAVE_ON_CARD).then_some(size)
}

/// What an image of `size` bytes with `image_free` free should grow to. None: it stays as it is.
pub fn grown_image_size(fs: &[u8], size: u64, image_free: u64, card_free: u64) -> Option<u64> {
    let want = want_free(fs, image_free.saturating_add(card_free));
    // With three quarters of it free it is left alone: most starts of PortMaster then change nothing.
    if image_free >= want / 4 * 3 || card_free <= LEAVE_ON_CARD {
        return None;
    }
    let mut to = size.saturating_add((want - image_free).min(card_free - LEAVE_ON_CARD));
    if is_fat(fs) {
        to = to.min(MAX_FILE_FAT);
    }
    let to = round_down(to);
    (to >= size.saturating_add(MIN_GROW)).then_some(to)
}

// ---- The file system in the image -----------------------------------------------------------------------------------

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Ext4Super {
    /// Lower case, dashed
    pub uuid: String,
    pub bytes: u64,
    pub free_bytes: u64,
    pub compat: u32,
    pub incompat: u32,
    pub ro_compat: u32,
}

/// Where ext4's superblock (fs/ext4/ext4.h struct ext4_super_block) begins in the image
pub const SUPER_AT: usize = 1024;
/// And how long it is
pub const SUPER_SIZE: usize = 1024;

const INCOMPAT_FILETYPE: u32 = 0x0002;
const INCOMPAT_RECOVER: u32 = 0x0004;
const INCOMPAT_EXTENTS: u32 = 0x0040;
const INCOMPAT_64BIT: u32 = 0x0080;
const INCOMPAT_FLEX_BG: u32 = 0x0200;
const OUR_INCOMPAT: u32 =
    INCOMPAT_FILETYPE | INCOMPAT_RECOVER | INCOMPAT_EXTENTS | INCOMPAT_64BIT | INCOMPAT_FLEX_BG;
/// has_journal, ext_attr, resize_inode, dir_index, sparse_super2
const OUR_COMPAT: u32 = 0x0004 | 0x0008 | 0x0010 | 0x0020 | 0x0200;
/// sparse_super, large_file, huge_file, dir_nlink, extra_isize, metadata_csum
const OUR_RO_COMPAT: u32 = 0x0001 | 0x0002 | 0x0008 | 0x0020 | 0x0040 | 0x0400;

impl Ext4Super {
    /// Of the first 2048 bytes of the image. None when it is no ext4 file system.
    pub fn parse(head: &[u8]) -> Option<Self> {
        let block: &[u8; SUPER_SIZE] = head.get(SUPER_AT..)?.first_chunk()?;
        let number = |at: usize| {
            let bytes = [block[at], block[at + 1], block[at + 2], block[at + 3]];
            u32::from_le_bytes(bytes)
        };
        let magic = number(0x38) & 0xffff;
        let log_block = number(0x18);
        if magic != 0xef53 || log_block > 6 {
            return None;
        }
        let block_size = 10 + log_block;
        let incompat = number(0x60);
        let blocks = |low: usize, high: usize| {
            let high = if incompat & INCOMPAT_64BIT != 0 {
                number(high)
            } else {
                0
            };
            u64::from(high) << 32 | u64::from(number(low))
        };
        let (all, free) = (blocks(0x04, 0x150), blocks(0x0c, 0x158));
        if all == 0 || all >> 44 != 0 || free > all {
            return None;
        }
        let hex: Vec<_> = block[0x68..0x78]
            .iter()
            .map(|c| format!("{c:02x}"))
            .collect();
        let part = |from: usize, to: usize| hex[from..to].concat();
        Some(Self {
            uuid: [
                part(0, 4),
                part(4, 6),
                part(6, 8),
                part(8, 10),
                part(10, 16),
            ]
            .join("-"),
            bytes: all << block_size,
            free_bytes: free << block_size,
            compat: number(0x5c),
            incompat,
            ro_compat: number(0x64),
        })
    }

    /// Only the features an image of ours has are mounted: the file is where a computer and a game can write, and the
    /// less of ext4 a strange one reaches, the better.
    pub fn known_features(&self) -> bool {
        self.compat & !OUR_COMPAT == 0
            && self.ro_compat & !OUR_RO_COMPAT == 0
            && self.incompat & !OUR_INCOMPAT == 0
    }
}

pub fn mke2fs_args(file: &[u8]) -> Vec<&[u8]> {
    let options = [
        "mke2fs -q -F -t ext4 -b 4096 -I 256 -i 16384 -m 0 -J size=16 -G 4096 -L",
        LABEL,
        // Named one by one, so /etc/mke2fs.conf of another e2fsprogs adds nothing known_features refuses.
        "-O none,has_journal,ext_attr,resize_inode,dir_index,filetype,extent,64bit,flex_bg,sparse_super,sparse_super2,large_file,huge_file,dir_nlink,extra_isize,metadata_csum",
        "-E packed_meta_blocks=1,num_backup_sb=0,lazy_itable_init=1,lazy_journal_init=1,nodiscard,root_owner=1000:1000",
    ];
    let words = options.into_iter().flat_map(|words| words.split(' '));
    words.map(str::as_bytes).chain([file]).collect()
}

/// mount(2)'s data, for a kernel that knows mb_optimize_scan (5.16) or not. noinit_itable: the inode tables are zeros
/// already, as the rest of the file is.
pub fn mount_data(optimize_scan: bool) -> &'static str {
    if optimize_scan {
        "errors=remount-ro,noinit_itable,mb_optimize_scan=0"
    } else {
        "errors=remount-ro,noinit_itable"
    }
}

// ---- The steps ------------------------------------------------------------------------------------------------------

/// What a job has to reach.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Goal {
    /// A drive came: its image is mounted when that is quick; nothing is made or repaired.
    #[default]
    Attach,
    /// A port starts: also made; where it cannot be, the port starts in the plain folder.
    Port,
    /// PortMaster starts: also made, and grown when it is nearly full.
    Browser,
}

impl Goal {
    pub fn name(self) -> &'static str {
        match self {
            Self::Attach => "attach",
            Self::Port => "port",
            Self::Browser => "browser",
        }
    }
}

/// How a job ended; also its child's exit status.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Outcome {
    Mounted = 0,
    /// No image, and the plain folder serves
    Folder = 10,
    /// Neither has room
    NoRoom = 11,
    /// The image cannot be repaired, or is no image of ours: left as it is
    Damaged = 12,
    /// Attach: left to the next start
    NeedsRepair = 13,
    /// The image could not be made or mounted
    Failed = 14,
}

impl Outcome {
    pub fn name(self) -> &'static str {
        match self {
            Self::Mounted => "mounted",
            Self::Folder => "the plain folder",
            Self::NoRoom => "no room",
            Self::Damaged => "damaged",
            Self::NeedsRepair => "needs a repair",
            Self::Failed => "failed",
        }
    }

    pub fn from_exit(code: i32) -> Self {
        let named = [
            Self::Mounted,
            Self::Folder,
            Self::NoRoom,
            Self::Damaged,
            Self::NeedsRepair,
        ];
        let mut named = named.into_iter();
        named.find(|o| *o as i32 == code).unwrap_or(Self::Failed)
    }
}

/// What a path is, no link followed.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum FileKind {
    None,
    File,
    Folder,
    /// A link among them
    Other,
}

/// Done, or the errno.
pub type Done = Result<(), i32>;

/// The system calls and programs.
pub trait PortsIo {
    fn kind(&mut self, path: &[u8]) -> FileKind;
    fn free_bytes(&mut self, path: &[u8]) -> Option<u64>;
    /// The start of a file, up to the end of its superblock, and the file's size.
    fn read_head(&mut self, path: &[u8]) -> Option<(Vec<u8>, u64)>;
    /// The superblock of a head that read_head gave, back in its place.
    fn write_super(&mut self, path: &[u8], head: &[u8]) -> Done;
    /// Made when missing: nano's (0755), or root's own (0700).
    fn make_folder(&mut self, path: &[u8], nanos: bool) -> Done;
    /// The file at `path` (made when missing, no link followed) has this size and the room for it.
    fn allocate(&mut self, path: &[u8], size: u64) -> Done;
    fn make_sparse(&mut self, path: &[u8], size: u64) -> Done;
    /// Writes the blocks of `from` that hold something into `to`, at their places.
    fn write_blocks(&mut self, from: &[u8], to: &[u8]) -> Done;
    /// A program's exit status, or -1.
    fn run(&mut self, argv: &[&[u8]]) -> i32;
    /// A file system that is still mounted somewhere is mounted here too, never a second time beside itself.
    fn mount_image(&mut self, image: &[u8], at: &[u8]) -> Done;
    /// A loop device has the file: its file system is mounted, if only in a launch's namespace.
    fn in_use(&mut self, image: &[u8]) -> bool;
    fn unmount(&mut self, at: &[u8]) -> Done;
    /// The top folder of a mounted image: nano's, 0755.
    fn give_to_nano(&mut self, path: &[u8]) -> Done;
    fn rename(&mut self, from: &[u8], to: &[u8]) -> Done;
    fn remove_file(&mut self, path: &[u8]) -> Done;
    /// The folder and everything in it. No other file system is entered.
    fn remove_folder(&mut self, path: &[u8]) -> Done;
    fn has_contents(&mut self, path: &[u8]) -> bool;
    fn copy_contents(&mut self, from: &[u8], to: &[u8]) -> Done;
    /// The file system that `path` is on
    fn sync_at(&mut self, path: &[u8]) -> Done;
    /// Empty when it cannot be read
    fn read_text(&mut self, path: &[u8]) -> Vec<u8>;
    /// Durable
    fn write_text(&mut self, path: &[u8], text: &[u8]) -> Done;
    fn log(&mut self, line: &str);
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Job {
    pub goal: Goal,
    pub drive: Option<Drive>,
    /// The drive's image is mounted now, and is to grow ([`Goal::Browser`]).
    pub mounted: bool,
    /// A port or PortMaster is parked behind the home. In the plain folder it goes on writing there, so what is there
    /// does not move.
    pub parked: bool,
}

/// Carries a job out. It may take minutes: the module runs it in a child.
pub fn run_job(io: &mut dyn PortsIo, job: &Job) -> Outcome {
    let Some(drive) = &job.drive else {
        if job.goal != Goal::Browser || folder_serves(io) {
            return Outcome::Folder;
        }
        return Outcome::NoRoom;
    };
    let image = drive.image();
    let mut steps = Steps {
        io,
        job,
        drive,
        image,
    };
    let end = steps.run();
    end.unwrap_or_else(|outcome| outcome)
}

/// Whether PortMaster can start in the plain folder: it is there already, or there is room for it.
pub fn folder_serves(io: &mut dyn PortsIo) -> bool {
    let program = format!("{PORTS_DIR}/PortMaster/PortMaster.sh");
    if io.kind(program.as_bytes()) == FileKind::File {
        return true;
    }
    let free = io.free_bytes(DATA_DIR.as_bytes());
    free.is_some_and(|free| free >= FOLDER_NEEDS)
}

const PORTS: &[u8] = PORTS_DIR.as_bytes();

/// Set in e2fsck's status when it could not work on the file at all
const NOT_OPENED: i32 = 8;
/// From here on it did not run, or a signal ended it.
const NOT_ITS_OWN: i32 = 126;

/// e2fsck: 0 nothing wrong, 1 repaired, 2 repaired and "reboot" (only for a mounted root).
fn checked_well(status: i32) -> bool {
    (0..=2).contains(&status)
}

/// The end of a job, early (Err) or at its last step.
type End = Result<Outcome, Outcome>;

struct Steps<'a> {
    io: &'a mut dyn PortsIo,
    job: &'a Job,
    drive: &'a Drive,
    image: Vec<u8>,
}

impl Steps<'_> {
    /// A line about the image, "<path> cannot be read".
    fn log_image(&mut self, what: &str) {
        self.io.log(&format!("{}{what}", show(&self.image)));
    }

    /// Logs "<what>: <the errno's text>" when a step failed that the job goes on without. Whether it went well.
    fn passed(&mut self, done: Done, what: &str) -> bool {
        if let Err(errno) = done {
            self.io.log(&format!("{what}: {}", strerror(errno)));
        }
        done.is_ok()
    }

    /// The same for a step the job ends with.
    fn needed(&mut self, done: Done, what: &str) -> Result<(), Outcome> {
        self.passed(done, what);
        done.map_err(|errno| match errno {
            ENOSPC => Outcome::NoRoom,
            _ => Outcome::Failed,
        })
    }

    fn failed(&mut self, why: &str) -> Outcome {
        self.io.log(why);
        Outcome::Failed
    }

    fn run(&mut self) -> End {
        if self.job.mounted {
            return self.grow_mounted();
        }
        match self.io.kind(&self.image) {
            FileKind::File => return self.use_image(),
            FileKind::None => {}
            _ => {
                self.log_image(" is not a file: left alone");
                return Err(Outcome::Damaged);
            }
        }
        // Made at the first start of a port or of PortMaster, when the user expects to wait: a port's saves are on the
        // card from its first game on (CU-CARD-FILES).
        if self.job.goal == Goal::Attach {
            return Ok(Outcome::Folder);
        }
        if self.job.parked && self.io.has_contents(PORTS) {
            self.io.log(
                "a port or PortMaster still runs in the plain folder: it moves in at another start",
            );
            return Ok(Outcome::Folder);
        }
        let made = self.make();
        // A port starts where it is, in the plain folder, unless that has moved in already.
        let folder = match made {
            Ok(_) => false,
            Err(_) if self.job.goal == Goal::Port => self.io.kind(&self.image) == FileKind::None,
            Err(_) => folder_serves(self.io),
        };
        if folder { Ok(Outcome::Folder) } else { made }
    }

    fn use_image(&mut self) -> End {
        let (found, _) = self.read_super()?;
        if self.io.in_use(&self.image) {
            // Unmounted here and still mounted in some namespace: no program may touch the file.
            self.io
                .log("the image is in use elsewhere: neither checked nor grown now");
            return self.mount_it(&found.uuid);
        }
        let known = self.is_known(&found.uuid);
        if !self.check(!known) {
            return Err(match self.job.goal {
                Goal::Attach => Outcome::NeedsRepair,
                _ => Outcome::Damaged,
            });
        }
        if !known {
            self.remember(&found.uuid);
        }
        // The check has replayed the journal: the free count is right only now.
        let mut uuid = found.uuid;
        if self.job.goal == Goal::Browser
            && let Ok((checked, size)) = self.read_super()
        {
            self.grow(&checked, size);
            uuid = checked.uuid;
        }
        self.mount_it(&uuid)
    }

    /// The mounted image has little room left. It grows only while nothing has it open: a program parked behind the
    /// home, or the sync of the ports' saves, keeps the size it has.
    fn grow_mounted(&mut self) -> End {
        let done = self.io.unmount(PORTS);
        if !self.passed(done, "the image is in use and does not grow now") {
            return Ok(Outcome::Mounted);
        }
        self.use_image()
    }

    /// The image's superblock and the file's size. An error when it is no image to mount.
    fn read_super(&mut self) -> Result<(Ext4Super, u64), Outcome> {
        let why = match self.io.read_head(&self.image) {
            None => " cannot be read".to_owned(),
            Some((head, size)) => match Ext4Super::parse(&head) {
                None => " holds no ext4 file system".to_owned(),
                Some(s) if !s.known_features() => {
                    " has ext4 features Thimsy does not use: not mounted".to_owned()
                }
                Some(s) if s.bytes > size => {
                    format!(" is cut short: {size} of {} bytes", s.bytes)
                }
                Some(s) => return Ok((s, size)),
            },
        };
        self.log_image(&why);
        Err(Outcome::Damaged)
    }

    /// Quick for an image unmounted as it should be; all of it for one this device has not seen, which a computer or
    /// another program may have written.
    fn check(&mut self, full: bool) -> bool {
        let quick = [&b"e2fsck"[..], b"-p", &self.image];
        let all = [&b"e2fsck"[..], b"-f", b"-p", &self.image];
        let status = self.io.run(if full { &all } else { &quick });
        if checked_well(status) {
            return true;
        }
        self.io.log(&format!("e2fsck -p gave {status}"));
        if self.job.goal == Goal::Attach {
            return false; // minutes maybe, and nobody asked for the ports
        }
        // Nobody can answer its questions on a handheld, and unrepaired it is lost all the same.
        let mut status = self.repair();
        let ran = (1..NOT_ITS_OWN).contains(&status);
        if ran && status & NOT_OPENED != 0 && self.put_super_back() {
            status = self.repair();
        }
        if !checked_well(status) {
            self.io.log(&format!(
                "e2fsck -y gave {status}: the image stays as it is, unused"
            ));
        }
        checked_well(status)
    }

    fn repair(&mut self) -> i32 {
        self.io.run(&[b"e2fsck", b"-f", b"-y", &self.image])
    }

    /// After a growth that was cut: the superblock from before it, if it is this image's.
    fn put_super_back(&mut self) -> bool {
        let saved = self.io.read_text(SAVED_HEAD.as_bytes());
        let fits = Ext4Super::parse(&saved).is_some_and(|was| {
            self.io.read_head(&self.image).is_some_and(|(head, size)| {
                let now = Ext4Super::parse(&head);
                now.is_some_and(|now| now.uuid == was.uuid && was.bytes <= size)
            })
        });
        if !fits {
            return false;
        }
        let what = "the superblock from before the growth is put back";
        let done = self.io.write_super(&self.image, &saved);
        if done.is_ok() {
            self.io.log(what);
        }
        self.passed(done, what)
    }

    fn grow(&mut self, s: &Ext4Super, size: u64) {
        let mb = |bytes: u64| bytes / MIB;
        let mut to = size;
        // The file has more than its file system: the power went between the two steps below.
        let unfinished = size >= s.bytes + STEP;
        if !unfinished {
            let card_free = self.io.free_bytes(&self.drive.path);
            let grown = card_free
                .and_then(|free| grown_image_size(&self.drive.fs, size, s.free_bytes, free));
            let Some(grown) = grown else { return };
            let done = self.io.allocate(&self.image, grown);
            if !self.passed(
                done,
                &format!("the image does not grow to {} MB", mb(grown)),
            ) {
                return; // what it was given meanwhile the next start uses (unfinished)
            }
            to = grown;
        }
        // resize2fs wants a full check first.
        if !self.check(true) {
            return;
        }
        let saved = match self.io.read_head(&self.image) {
            Some((head, _)) => self.io.write_text(SAVED_HEAD.as_bytes(), &head),
            None => Err(EIO),
        };
        if !self.passed(
            saved,
            "the image does not grow, its superblock cannot be kept",
        ) {
            return;
        }
        let status = self.io.run(&[b"resize2fs", &self.image]);
        self.io.log(&match status {
            0 => format!("the image grew to {} MB", mb(to)),
            _ => format!("resize2fs gave {status}"),
        });
        if status == 0 || self.check(true) {
            let _ = self.io.remove_file(SAVED_HEAD.as_bytes());
        }
    }

    fn make(&mut self) -> End {
        let part = self.drive.at(NEW_IMAGE_NAME);
        let _ = self.io.remove_file(&part); // one that was cut short
        let Some(card_free) = self.io.free_bytes(&self.drive.path) else {
            return Err(self.failed("the drive's free room cannot be read"));
        };
        let Some(size) = new_image_size(&self.drive.fs, card_free) else {
            let (free, path) = (card_free / MIB, show(&self.drive.path));
            self.io
                .log(&format!("no room for an image: {free} MB free on {path}"));
            return Err(Outcome::NoRoom);
        };
        for (folder, nanos) in [(self.drive.at(IMAGE_DIR), true), (WORK_DIR.into(), false)] {
            let made = self.io.make_folder(&folder, nanos);
            self.needed(made, &show(&folder))?;
        }
        let skeleton = format!("{WORK_DIR}/new.img").into_bytes();
        let filled = self.fill(&part, &skeleton, size);
        let _ = self.io.remove_file(&skeleton);
        if filled.is_err() {
            let _ = self.io.remove_file(&part);
        }
        self.mount_it(&filled?)
    }

    /// The new image, with what the plain folder has, under its own name; its UUID. Until that rename the plain folder
    /// is the ports' and is whole; after it the image is, and the folder is set aside in one step.
    fn fill(&mut self, part: &[u8], skeleton: &[u8], size: u64) -> Result<String, Outcome> {
        let allocated = self.io.allocate(part, size);
        if let Err(ENOSPC | EFBIG) = allocated {
            return Err(Outcome::NoRoom);
        }
        self.needed(allocated, &show(part))?;
        let sparse = self.io.make_sparse(skeleton, size);
        self.needed(sparse, &show(skeleton))?;
        let status = self.io.run(&mke2fs_args(skeleton));
        if status != 0 {
            return Err(self.failed(&format!("mke2fs gave {status}")));
        }
        let written = self.io.write_blocks(skeleton, part);
        self.needed(written, &format!("writing {}", show(part)))?;
        let head = self.io.read_head(part);
        let Some(made) = head.and_then(|(head, _)| Ext4Super::parse(&head)) else {
            return Err(self.failed(&format!("{} reads back wrong", show(part))));
        };
        let moves = self.io.has_contents(PORTS);
        if moves {
            self.move_in(part)?;
        }
        let named = self
            .io
            .sync_at(part)
            .and_then(|()| self.io.rename(part, &self.image))
            .and_then(|()| self.io.sync_at(&self.drive.path));
        let image = show(&self.image).into_owned();
        self.needed(named, &image)?;
        self.remember(&made.uuid);
        if moves {
            // A cut just before this leaves both, and the folder under the image: room lost, no file.
            let old = format!("{OLD_PORTS}{}", made.uuid);
            let aside = self.io.rename(PORTS, old.as_bytes());
            self.passed(aside, "the old folder stays, under the image");
        }
        self.io.log(&format!("made {image}, {} MB", size / MIB));
        Ok(made.uuid)
    }

    fn move_in(&mut self, part: &[u8]) -> Result<(), Outcome> {
        let filled = format!("{WORK_DIR}/image").into_bytes();
        let mounted = self
            .io
            .make_folder(&filled, false)
            .and_then(|()| self.io.mount_image(part, &filled));
        self.needed(mounted, "mounting the new image")?;
        self.io
            .log(&format!("moving what is in {PORTS_DIR} into the image"));
        let copied = self
            .io
            .copy_contents(PORTS, &filled)
            .and_then(|()| self.io.sync_at(&filled));
        let unmounted = self.io.unmount(&filled);
        self.needed(copied.and(unmounted), "copying the ports")
    }

    fn mount_it(&mut self, uuid: &str) -> End {
        if self.io.has_contents(PORTS) {
            self.io.log(&format!(
                "{PORTS_DIR} has files of its own, which the image covers while it is mounted"
            ));
        }
        let mounted = self
            .io
            .make_folder(PORTS, true)
            .and_then(|()| self.io.mount_image(&self.image, PORTS));
        let what = format!("mounting {}", show(&self.image));
        if !self.passed(mounted, &what) {
            return Err(Outcome::Failed);
        }
        let given = self.io.give_to_nano(PORTS);
        self.passed(given, "its top folder keeps its owner");
        // What this image has taken over goes from the data partition, now that the image is there.
        let old = format!("{OLD_PORTS}{uuid}");
        if self.io.kind(old.as_bytes()) == FileKind::Folder {
            let removed = self.io.remove_folder(old.as_bytes());
            self.passed(removed, &format!("{old} is not removed yet"));
        }
        Ok(Outcome::Mounted)
    }

    fn is_known(&mut self, uuid: &str) -> bool {
        let known = self.io.read_text(KNOWN_IMAGES.as_bytes());
        known
            .split(|c| *c == b'\n')
            .any(|line| line == uuid.as_bytes())
    }

    fn remember(&mut self, uuid: &str) {
        if self.is_known(uuid) {
            return;
        }
        let mut text = self.io.read_text(KNOWN_IMAGES.as_bytes());
        if text.last().is_some_and(|c| *c != b'\n') {
            text.push(b'\n');
        }
        text.extend(format!("{uuid}\n").bytes());
        let written = self.io.write_text(KNOWN_IMAGES.as_bytes(), &text);
        self.passed(written, KNOWN_IMAGES); // else it is checked in full again
    }
}
