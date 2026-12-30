// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What thimsy-swap does (DECISIONS.md CU-MEMORY; linux/docs/session.md "Compressed memory and the swap file"):
//!
//! ```text
//!   /dev/zram0                    the swap area, compressed, as large as the memory
//!    -> dm "thimsy-swap"          encrypts, with a key nobody keeps
//!    -> dm "thimsy-swap-room"     the start goes to the file, the rest is an error
//!    -> /dev/loopN                without the page cache
//!    -> <drive>/.thimsy-swap/pages
//! ```
//!
//! zram writes to the lowest free block, so the file only needs to be as long as what is in it. It grows and shrinks by
//! changing the room's table; everything above keeps its size.
//!
//! Each command first asks the kernel how things stand and finishes or takes back what an earlier run left half done,
//! so the program may be killed at any moment.

use nano_rules::swap_plan::{self as plan, Level, PAGE};
use thimsy_base::number;
use thimsy_base::sys::{EBUSY, EEXIST, EINTR, EINVAL, EIO, ENOENT, ENOTEMPTY, strerror};

use crate::cover::folder_of;
use crate::report::{Report, meminfo};
use crate::sys::{DmTarget, EMEDIUMTYPE, ENXIO, Outcome, SwapSys};
use crate::{is_space, words};

pub const CRYPT: &str = "thimsy-swap";
pub const ROOM: &str = "thimsy-swap-room";

const SECTOR: i64 = 512;
/// How long something may still be held after it was let go.
const BUSY_WAIT_MS: i64 = 2000;

const RESET: &str = "/sys/block/zram0/reset";
const DISKSIZE: &str = "/sys/block/zram0/disksize";
const BACKING_DEV: &str = "/sys/block/zram0/backing_dev";
const IDLE: &str = "/sys/block/zram0/idle";
const WRITEBACK: &str = "/sys/block/zram0/writeback";
const WRITEBACK_LIMIT: &str = "/sys/block/zram0/writeback_limit";
const OOM_SCORE: &str = "/proc/self/oom_score_adj";

/// Why a command failed, for the line that the program ends with.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Why(pub Vec<u8>);

impl Why {
    fn new(text: impl Into<Vec<u8>>) -> Self {
        Self(text.into())
    }
}

type Done<T = ()> = Result<T, Why>;

/// Names what the system was asked for when it refused.
trait Doing<T> {
    fn doing(self, what: impl AsRef<[u8]>) -> Done<T>;
}

impl<T> Doing<T> for Outcome<T> {
    fn doing(self, what: impl AsRef<[u8]>) -> Done<T> {
        self.map_err(|e| Why([what.as_ref(), b": ", strerror(e).as_bytes()].concat()))
    }
}

/// How things stand.
#[derive(Clone, Debug, Default)]
struct Status {
    /// The swap area is in use.
    on: bool,
    /// Old pages can go to a card.
    backing: bool,
    /// bytes
    area: i64,
    /// bytes the room gives to the file
    file: i64,
    used_blocks: i64,
    peak_blocks: i64,
    /// since the area was made
    wrote_blocks: i64,
    /// bytes of pages in the area, on the card or not
    stored: i64,
    /// bytes of memory the compressed part takes
    mem: i64,
    /// the loop device's number
    held_by: u32,
    /// empty for none
    drive: Vec<u8>,
    /// The file was cut because the drive was short.
    gave_back: bool,
}

/// How much [`SwapStack::write_old`] may write, and of what.
#[derive(Clone, Debug)]
pub struct WriteOrder {
    /// bytes, while there is some memory left
    pub budget: i64,
    /// bytes, when a program is about to wait
    pub urgent: i64,
    /// What to ask the kernel for, one for each of [`plan::AGES`]; 0: skip.
    pub ages: Vec<i64>,
    pub max_ms: i64,
}

impl WriteOrder {
    pub const MAX_MS: i64 = 60 * 1000;
}

/// Why a step wrote nothing though there was a page to write.
enum Refused {
    /// The kernel does not know the order.
    Unknown(Why),
    Failed(Why),
}

impl From<Why> for Refused {
    fn from(why: Why) -> Self {
        Self::Failed(why)
    }
}

struct Cipher {
    name: &'static str,
    key_bytes: usize,
}

const AES: Cipher = Cipher {
    name: "aes-xts-plain64",
    key_bytes: 64,
};
const ADIANTUM: Cipher = Cipher {
    name: "xchacha12,aes-adiantum-plain64",
    key_bytes: 32,
};

/// The numbers at the start of a line ("mm_stat"), up to the first word that is none.
fn numbers(text: &[u8]) -> Vec<i64> {
    let mut found = vec![];
    let mut rest = text;
    loop {
        rest = &rest[rest.iter().take_while(|c| is_space(c)).count()..];
        let sign = usize::from(matches!(rest, [b'+' | b'-', ..]));
        let digits = rest[sign..]
            .iter()
            .take_while(|c| c.is_ascii_digit())
            .count();
        let (word, after) = rest.split_at(sign + digits);
        // None too for a sign alone, and for a number out of range.
        let Some(n) = number::exact(word) else {
            return found;
        };
        found.push(n);
        rest = after;
    }
}

/// Without the spaces and line ends after it.
fn trimmed(mut text: &[u8]) -> &[u8] {
    while let [rest @ .., b'\n' | b' '] = text {
        text = rest;
    }
    text
}

fn contains(text: &[u8], what: &[u8]) -> bool {
    text.windows(what.len()).any(|w| w == what)
}

/// The CPU has the AES instructions: arm64's "Features : ... aes ...", x86's "flags".
fn cpu_has_aes(cpuinfo: &[u8]) -> bool {
    let mut lines = cpuinfo.split(|c| *c == b'\n');
    lines.any(|line| {
        (line.starts_with(b"Features") || line.starts_with(b"flags"))
            && words(line).any(|w| w == b"aes")
    })
}

fn remove(sys: &mut dyn SwapSys, name: &str) -> Outcome {
    match sys.dm_remove(name) {
        Err(ENXIO) => Ok(()),
        other => other,
    }
}

/// A new device with this table in use.
fn make_device(sys: &mut dyn SwapSys, name: &str, table: &[DmTarget]) -> Outcome {
    sys.dm_create(name)?;
    sys.dm_load(name, table)?;
    sys.dm_switch(name)
}

/// The one line of a table that gives all of the device to `kind`.
fn whole(sectors: u64, kind: &str, params: String) -> [DmTarget; 1] {
    [DmTarget {
        start: 0,
        length: sectors,
        kind: kind.into(),
        params,
    }]
}

/// Each command returns why it failed; [`Self::report`] is the line that the program ends with.
pub struct SwapStack<'a> {
    sys: &'a mut dyn SwapSys,
    now: Status,
    /// why the card is not used, or what ended the writing
    note: Vec<u8>,
    /// bytes, by this run
    wrote: i64,
    drive_open: bool,
}

impl<'a> SwapStack<'a> {
    pub fn new(sys: &'a mut dyn SwapSys) -> Self {
        Self {
            sys,
            now: Status::default(),
            note: vec![],
            wrote: 0,
            drive_open: false,
        }
    }

    pub fn report(&self, outcome: &Done) -> Report {
        let now = &self.now;
        let state = match now.file {
            _ if !now.on => "off",
            1.. => "card",
            _ => "memory",
        };
        Report {
            ok: outcome.is_ok(),
            state: state.into(),
            backing: now.backing,
            size: now.area,
            file: now.file,
            used: now.used_blocks * PAGE,
            stored: now.stored,
            mem: now.mem,
            wrote: self.wrote,
            why: match outcome {
                Ok(()) => self.note.clone(),
                Err(why) => why.0.clone(),
            },
        }
    }

    // ---- How things stand ----

    /// The drive, whether the file was cut for it, and the highest block that may be in use, which is returned.
    fn read_note(&mut self) -> Option<i64> {
        let mut peak = None;
        let text = self.sys.read_note().unwrap_or_default();
        for line in text.split(|c| *c == b'\n') {
            if let Some(blocks) = line.strip_prefix(b"peak=") {
                peak = Some(number::leading_long(blocks));
            } else if let Some(drive) = line.strip_prefix(b"drive=") {
                self.now.drive = drive.to_vec();
            } else if let Some(gave_back) = line.strip_prefix(b"gave_back=") {
                self.now.gave_back = gave_back == b"1";
            }
        }
        peak
    }

    fn write_note(&mut self) -> Done {
        let (peak, gave_back) = (self.now.peak_blocks, u8::from(self.now.gave_back));
        let rest = format!("\npeak={peak}\ngave_back={gave_back}\n");
        let text = [b"drive=", &self.now.drive[..], rest.as_bytes()].concat();
        self.sys.write_note(&text).doing("the note in /run")
    }

    fn read_stats(&mut self) -> Done {
        let text = self.sys.read("/sys/block/zram0/mm_stat").doing("mm_stat")?;
        (self.now.stored, self.now.mem) = match numbers(&text)[..] {
            [stored, _, mem, ..] => (stored, mem),
            _ => (0, 0),
        };
        (self.now.used_blocks, self.now.wrote_blocks) = (0, 0);
        if !self.now.backing {
            return Ok(());
        }
        let text = self.sys.read("/sys/block/zram0/bd_stat").doing("bd_stat")?;
        let [used, _, wrote, ..] = numbers(&text)[..] else {
            return Err(Why([b"bd_stat reads \"", trimmed(&text), b"\""].concat()));
        };
        (self.now.used_blocks, self.now.wrote_blocks) = (used, wrote);
        Ok(())
    }

    fn look(&mut self) -> Done {
        self.now = Status::default();
        let peak = self.read_note();
        if let Ok(text) = self.sys.read("/proc/swaps") {
            let names: [&[u8]; 3] = [b"/dev/zram0 ", b"/dev/zram0\t", b"/dev/block/zram0"];
            self.now.on = names.iter().any(|name| contains(&text, name));
        }
        if let Ok(text) = self.sys.read(DISKSIZE) {
            self.now.area = number::leading_long(&text);
        }
        if let Ok(text) = self.sys.read(BACKING_DEV) {
            self.now.backing = !matches!(trimmed(&text), b"none" | b"");
        }
        if let Ok(room) = self.sys.dm_info(ROOM)
            && let Some(part) = room.table.first()
            && part.kind == "linear"
        {
            self.now.file = i64::try_from(part.length)
                .unwrap_or(i64::MAX)
                .saturating_mul(SECTOR);
            // "7:N 0"
            if let Some((_, minor)) = part.params.split_once(':') {
                self.now.held_by = number::leading_long(minor.as_bytes()) as u32;
            }
        }
        if self.now.area > 0 {
            self.read_stats()?;
        }
        // Without the note, any block of the file may be in use.
        let blocks = self.now.file / PAGE;
        self.now.peak_blocks = match peak {
            _ if self.now.used_blocks == 0 => 0,
            Some(peak) if (0..=blocks).contains(&peak) => peak,
            _ => blocks,
        };
        Ok(())
    }

    /// After [`Self::look`], half-done work. The room's live table is the truth: a waiting one goes, and the file is as
    /// long as the room says.
    fn mend(&mut self) -> Done {
        if self.sys.dm_info(ROOM).is_ok_and(|room| room.loaded) {
            self.sys.dm_clear(ROOM).doing("the room's waiting table")?;
        }
        if self.now.drive.is_empty() {
            return Ok(());
        }
        if let Err(why) = self.open_drive() {
            // The drive is gone. With a file in use nothing can be done about it here.
            self.note = why.0;
            return Ok(());
        }
        let file = self.now.file;
        match self.sys.file_size() {
            Err(ENOENT) if file == 0 => Ok(()),
            Err(ENOENT) => Err(Why::new("the swap file is gone while it is in use")),
            Err(e) => Err(e).doing("the swap file"),
            Ok(_) if file == 0 => self.sys.remove_file().doing("a swap file that was left"),
            Ok(size) if size > file => self.cut_file(file),
            Ok(_) => Ok(()),
        }
    }

    /// The file and its loop device; the room is as small already.
    fn cut_file(&mut self, file: i64) -> Done {
        let sys = &mut *self.sys;
        let cut = sys.open_file().and_then(|()| sys.cut(file));
        cut.and_then(|()| sys.loop_fit(self.now.held_by))
            .doing("cutting the swap file")
    }

    fn open_drive(&mut self) -> Done {
        if self.drive_open {
            return Ok(());
        }
        if self.now.drive.is_empty() {
            return Err(Why::new("no games drive"));
        }
        match self.sys.open_drive(&self.now.drive) {
            Err(EMEDIUMTYPE) => return Err(Why::new("the games drive is not exFAT")),
            other => other.doing(&self.now.drive)?,
        }
        self.drive_open = true;
        Ok(())
    }

    // ---- Making and taking away the area ----

    /// Tries again while it says EBUSY.
    fn patient(&mut self, call: impl Fn(&mut dyn SwapSys) -> Outcome) -> Outcome {
        let until = self.sys.now_ms() + BUSY_WAIT_MS;
        loop {
            let outcome = call(self.sys);
            if outcome != Err(EBUSY) || self.sys.now_ms() >= until {
                return outcome;
            }
            self.sys.sleep_ms(20);
        }
    }

    fn reset_zram(&mut self) -> Outcome {
        self.patient(|sys| sys.write(RESET, "1"))
    }

    fn tear_down_devices(&mut self) -> Done {
        self.patient(|sys| remove(sys, CRYPT))
            .doing("removing the encryption")?;
        self.patient(|sys| remove(sys, ROOM))
            .doing("removing the room")
    }

    /// Until nothing holds the swap file any more.
    fn wait_for_loop(&mut self, minor: u32) -> Done {
        let until = self.sys.now_ms() + BUSY_WAIT_MS;
        while self.sys.loop_bound(minor) {
            if self.sys.now_ms() >= until {
                return Err(Why::new(format!(
                    "/dev/loop{minor} still holds the swap file"
                )));
            }
            self.sys.sleep_ms(20);
        }
        Ok(())
    }

    /// The area is not in use: zram, the devices and the file go.
    fn tear_down(&mut self) -> Done {
        match self.reset_zram() {
            Err(ENOENT) => {}
            other => other.doing("resetting zram")?,
        }
        self.tear_down_devices()?;
        if self.now.file > 0 {
            self.wait_for_loop(self.now.held_by)?;
        }
        self.now = Status {
            wrote_blocks: self.now.wrote_blocks,
            held_by: self.now.held_by,
            drive: std::mem::take(&mut self.now.drive),
            ..Status::default()
        };
        if !self.now.drive.is_empty() && self.open_drive().is_ok() {
            match self.sys.remove_file() {
                Err(ENOENT) => {}
                other => other.doing("deleting the swap file")?,
            }
        }
        self.write_note()
    }

    /// The two devices under zram, the room all errors. An error is why there is no card.
    fn build_backing(&mut self, area: i64) -> Done {
        if self.sys.read(BACKING_DEV).is_err() {
            return Err(Why::new(
                "this kernel cannot write compressed memory to a card",
            ));
        }
        let has_aes = cpu_has_aes(&self.sys.read("/proc/cpuinfo").unwrap_or_default());
        let cipher = if has_aes { AES } else { ADIANTUM };
        let sectors = (area / SECTOR) as u64;
        let key = format!("{CRYPT}:pages");
        let sys = &mut *self.sys;

        make_device(sys, ROOM, &whole(sectors, "error", String::new())).doing("the room")?;
        let room = sys.dm_info(ROOM).doing("the room")?;

        sys.make_key(&key, cipher.key_bytes).doing("the key")?;
        // The key's name, never the key: a table can be read back.
        let params = format!(
            "{} :{}:logon:{key} 0 {}:{} 0 2 sector_size:4096 iv_large_sectors",
            cipher.name, cipher.key_bytes, room.major, room.minor
        );
        let made = make_device(sys, CRYPT, &whole(sectors, "crypt", params));
        sys.drop_key();
        let crypt = made.and_then(|()| sys.dm_info(CRYPT));
        let crypt = crypt.doing(format!("the encryption ({})", cipher.name))?;

        let device = format!("/dev/dm-{}", crypt.minor);
        sys.write(BACKING_DEV, &device)
            .doing("zram's backing device")?;
        let limit = sys.write("/sys/block/zram0/writeback_limit_enable", "1");
        limit
            .and_then(|()| sys.write(WRITEBACK_LIMIT, "0"))
            .doing("zram's write limit")
    }

    /// Before zram has a size. A kernel that knows neither keeps its own ways.
    fn choose_compression(&mut self) {
        // Fast rather than small.
        let _ = self.sys.write("/sys/block/zram0/comp_algorithm", "lz4");
        // A page goes to the card as it is held, so none is unpacked and packed for it (7.0 and later).
        let _ = self.sys.write("/sys/block/zram0/compressed_writeback", "1");
    }

    /// The area, from nothing.
    fn build(&mut self) -> Done {
        const MEMORY: &str = "the size of the memory";
        let text = self.sys.read("/proc/meminfo").doing(MEMORY)?;
        let area = plan::area_bytes(meminfo(&text, "MemTotal").unwrap_or(0));
        if area == 0 {
            return Err(Why::new(MEMORY));
        }
        if self.sys.read(DISKSIZE).is_err() {
            return Err(Why::new("this system has no compressed memory (zram)"));
        }

        self.choose_compression();
        let card = self.build_backing(area);
        let backing = card.is_ok();
        if let Err(why) = card {
            self.note = why.0;
            // Compressed memory alone, from a clean zram: never a card without the encryption.
            self.reset_zram().doing("resetting zram")?;
            self.tear_down_devices()?;
            self.choose_compression();
        }
        self.sys
            .write(DISKSIZE, &area.to_string())
            .doing("zram's size")?;
        self.sys.swap_header(area).doing("the swap area's header")?;
        self.sys.swap_on().doing("swapon")?;
        // Only swapon reads the header. Left there it would go to the card one day and keep the file alive.
        if let Err(e) = self.sys.drop_header()
            && self.note.is_empty()
        {
            self.note = format!("the header stays in the area: {}", strerror(e)).into();
        }
        // One page at a time: a compressed page is no quicker to fetch with its neighbours.
        let _ = self.sys.write("/proc/sys/vm/page-cluster", "0");
        self.now.on = true;
        self.now.backing = backing;
        self.now.area = area;
        (self.now.file, self.now.used_blocks, self.now.peak_blocks) = (0, 0, 0);
        self.now.gave_back = false;
        self.write_note()?;
        self.read_stats()
    }

    /// Compressed memory, with a card behind it that has no file yet.
    pub fn start(&mut self) -> Done {
        self.look()?;
        if self.now.on {
            return self.mend();
        }
        // Nothing, or a start that was cut short.
        if self.now.area > 0
            || self.now.backing
            || self.sys.dm_info(CRYPT).is_ok()
            || self.sys.dm_info(ROOM).is_ok()
        {
            self.tear_down()?;
        }
        self.build()
    }

    pub fn status(&mut self) -> Done {
        self.look()
    }

    /// The drive that may hold the file: its folder and the cover. No file yet.
    pub fn place(&mut self, drive: &[u8]) -> Done {
        self.look()?;
        if !self.now.on {
            return Err(Why::new("the swap area is not in use"));
        }
        if self.now.file > 0 {
            if drive == self.now.drive {
                return self.mend();
            }
            return Err(Why([b"the file is on ", &self.now.drive[..]].concat()));
        }
        self.now.drive = drive.to_vec();
        if let Err(why) = self.open_drive() {
            self.now.drive.clear();
            return Err(why);
        }
        let folder = folder_of(drive);
        self.sys.make_folder().doing(&folder)?;
        match self.sys.remove_file() {
            Err(ENOENT) => {}
            other => other.doing("a swap file that was left")?, // by a power cut
        }
        self.sys
            .cover(drive)
            .doing([b"covering ", &folder[..]].concat())?;
        self.write_note()
    }

    // ---- The file's size ----

    fn set_room(&mut self, file: i64, minor: u32) -> Done {
        let (all, part) = ((self.now.area / SECTOR) as u64, (file / SECTOR) as u64);
        let line = |start, end, kind: &str, params| DmTarget {
            start,
            length: end - start,
            kind: kind.into(),
            params,
        };
        let mut table = vec![];
        if part > 0 {
            table.push(line(0, part, "linear", format!("7:{minor} 0")));
        }
        if part < all {
            table.push(line(part, all, "error", String::new()));
        }
        self.sys.dm_load(ROOM, &table).doing("the room's table")?;
        // A signal can cut the pause short; the old table then stays in use.
        let mut changed = self.sys.dm_switch(ROOM);
        for _ in 0..4 {
            if changed != Err(EINTR) {
                break;
            }
            changed = self.sys.dm_switch(ROOM);
        }
        if changed.is_err() {
            let _ = self.sys.dm_clear(ROOM);
        }
        changed.doing("changing the room")?;
        self.now.file = file;
        self.now.held_by = minor;
        Ok(())
    }

    /// The room last: the file, then the loop device, then the table, so nothing is ever sent past an end.
    fn grow(&mut self, file: i64) -> Done {
        self.open_drive()?;
        let was = self.now.file;
        if was == 0 {
            let reached = |who: Vec<u8>| Why([b"the folder can be reached: ", &who[..]].concat());
            self.sys.covered().map_err(reached)?;
        }
        let grown = self
            .grow_file(file)
            .and_then(|minor| self.set_room(file, minor));
        self.sys.loop_let_go();
        if grown.is_err() {
            if was == 0 {
                let _ = self.sys.remove_file();
            } else if self.sys.cut(was).is_ok() {
                let _ = self.sys.loop_fit(self.now.held_by);
            }
        }
        grown
    }

    /// The file and the loop device, whose number it returns.
    fn grow_file(&mut self, file: i64) -> Done<u32> {
        const LOOP: &str = "the loop device";
        let first = self.now.file == 0;
        if first {
            self.sys.make_file().doing("the swap file")?;
        } else {
            self.sys.open_file().doing("opening the swap file")?;
        }
        let megabytes = file / plan::MIB;
        self.sys
            .reserve(file)
            .doing(format!("room for {megabytes} MB on the games drive"))?;
        let minor = if first {
            self.sys.loop_attach().doing(LOOP)?
        } else {
            let minor = self.now.held_by;
            self.sys.loop_fit(minor).doing(LOOP)?;
            minor
        };
        // exFAT may cut a file back to what was written when another user of it closes it.
        if self.sys.file_size().doing(LOOP)? < file {
            return Err(EIO).doing(LOOP);
        }
        Ok(minor)
    }

    /// The room first: from then on nothing goes past the new end, and the file can be cut.
    fn shrink(&mut self, file: i64) -> Done {
        if file >= self.now.file {
            return Ok(());
        }
        self.open_drive()?;
        self.set_room(file, self.now.held_by)?;
        if file > 0 {
            return self.cut_file(file);
        }
        self.wait_for_loop(self.now.held_by)?;
        match self.sys.remove_file() {
            Err(ENOENT) => Ok(()),
            other => other.doing("deleting the swap file"),
        }
    }

    /// Cuts the file to what is in use; an empty one goes.
    pub fn trim(&mut self, drive_short: bool) -> Done {
        self.look()?;
        self.mend()?;
        if self.now.file == 0 {
            return Ok(());
        }
        let file = plan::trimmed_bytes(self.now.used_blocks, self.now.peak_blocks, self.now.file);
        if drive_short && file < self.now.file {
            self.now.gave_back = true;
        }
        self.shrink(file)?;
        self.now.peak_blocks = self.now.peak_blocks.min(self.now.file / PAGE);
        self.write_note()
    }

    // ---- Old pages to the card ----

    fn step_fits(&self, blocks: i64, file: i64) -> bool {
        plan::step_fits(self.now.used_blocks, blocks, file, self.now.area)
    }

    /// Room for `blocks` more. False: the drive has no more to give.
    fn make_room_for(&mut self, blocks: i64) -> Done<bool> {
        if self.step_fits(blocks, self.now.file) {
            return Ok(true);
        }
        self.open_drive()?;
        let space = self.sys.space().doing("the free space")?;
        let now = &self.now;
        let next =
            plan::next_file_bytes(now.file, now.area, space.free, space.total, now.gave_back);
        let Some(next) = next.filter(|next| self.step_fits(blocks, *next)) else {
            return Ok(false);
        };
        self.grow(next)?;
        self.now.gave_back = false;
        Ok(true)
    }

    /// Writes `what`, at most so many blocks of it. Returns how many went.
    fn write_step(&mut self, what: &str, blocks: i64) -> Result<i64, Refused> {
        let now = &mut self.now;
        let before = now.wrote_blocks;
        // Noted before a block can be taken.
        now.peak_blocks = plan::peak_after(now.peak_blocks, now.used_blocks, blocks, now.file);
        self.write_note()?;
        self.sys
            .write(WRITEBACK_LIMIT, &blocks.to_string())
            .doing("the write limit")?;
        // EIO is also what it says when the limit ended the step, so the count tells what happened.
        let said = self.sys.write(WRITEBACK, what);
        let _ = self.sys.write(WRITEBACK_LIMIT, "0");
        self.read_stats()?;
        let wrote = self.now.wrote_blocks - before;
        self.wrote += wrote * PAGE;
        if wrote > 0 || said.is_ok() {
            return Ok(wrote);
        }
        said.doing("writing to the card")
            .map(|()| 0)
            .map_err(|why| match said {
                Err(EINVAL) => Refused::Unknown(why),
                _ => Refused::Failed(why),
            })
    }

    /// Old pages to the card, a step at a time, until there is enough memory or nothing more to do.
    pub fn write_old(&mut self, order: &WriteOrder) -> Done {
        self.look()?;
        if !self.now.on || !self.now.backing {
            return Err(Why::new("there is nothing to write to a card with"));
        }
        self.mend()?;
        if self.now.drive.is_empty() {
            return Err(Why::new("no games drive"));
        }
        if let Some(ended_by) = self.write_steps(order)? {
            self.note = ended_by.into();
        }
        Ok(())
    }

    /// What ended the writing, unless it was enough memory, the time or a signal.
    fn write_steps(&mut self, order: &WriteOrder) -> Done<Option<&'static str>> {
        let area = self.now.area;
        let began = self.sys.now_ms();
        let mut age = 0; // the next of the ages to mark
        let mut marked = false; // pages of an age are marked and not all written yet
        let mut by_age = true; // the kernel knows ages at all
        let mut windows = true; // it takes a range of pages (6.16 and later)
        let mut window = 0; // the next page to look at, for any age
        let mut since_wrote = 0; // pages looked at since one was written
        loop {
            let text = self.sys.read("/proc/meminfo").unwrap_or_default();
            let avail = meminfo(&text, "MemAvailable").filter(|avail| *avail >= 0);
            let avail = avail.ok_or_else(|| Why::new("the free memory"))?;
            let level = plan::level_of(avail, area).max(Level::Low);
            if plan::enough(avail, area)
                || self.sys.stopped()
                || self.sys.now_ms() - began >= order.max_ms
            {
                return Ok(None);
            }
            if !plan::worth_writing(level, self.now.mem, area) {
                return Ok(Some("little is held compressed"));
            }
            let pressing = level == Level::Pressing;
            let left = if pressing { order.urgent } else { order.budget } - self.wrote;
            let blocks = plan::STEP_PAGES.min(left / PAGE);
            if blocks <= 0 {
                return Ok(Some("enough was written for this hour"));
            }
            self.open_drive()?;
            let space = self.sys.space().doing("the free space")?;
            if plan::drive_short(space.free, space.total) {
                return Ok(Some("the games drive is nearly full"));
            }

            // Which pages: those of the oldest age that has any left, then, when it is pressing, any.
            if !marked && by_age && age < plan::ages_for(level) {
                let asked = order.ages.get(age).copied().unwrap_or(0);
                if asked <= 0 {
                    age += 1;
                    continue;
                }
                match self.sys.write(IDLE, &asked.to_string()) {
                    Err(EINVAL) => {
                        by_age = false; // a kernel that keeps no times
                        continue;
                    }
                    other => other.doing("marking old pages")?,
                }
                marked = true;
            }
            if !marked && !by_age && age == 0 {
                // Mark them all; whatever is used meanwhile loses its mark.
                self.sys.write(IDLE, "all").doing("marking pages")?;
                self.sys.sleep_ms(match level {
                    Level::Pressing => 3000,
                    Level::VeryLow => 10_000,
                    _ => 30_000,
                });
                marked = true;
            }
            let pages = area / PAGE;
            let what = if marked {
                "idle".to_owned()
            } else if pressing && windows && since_wrote < pages {
                if window >= pages {
                    window = 0;
                }
                let last = (window + plan::WINDOW_PAGES).min(pages) - 1;
                format!("page_indexes={window}-{last}")
            } else {
                return Ok(Some("no page is old enough"));
            };

            // The file does not grow for nothing: with a limit of 0 the kernel says EIO when there is a page to write,
            // and nothing when there is none.
            let some = self.step_fits(blocks, self.now.file)
                || match self.sys.write(WRITEBACK, &what) {
                    Err(EINVAL) if !marked => {
                        windows = false; // before 6.16
                        continue;
                    }
                    asked => asked.is_err(),
                };
            if some && !self.make_room_for(blocks)? {
                return Ok(Some("the games drive has no more to give"));
            }
            let before = self.sys.now_ms();
            let step = if some {
                self.write_step(&what, blocks)
            } else {
                Ok(0)
            };
            let wrote = match step {
                Ok(wrote) => wrote,
                Err(Refused::Unknown(_)) if !marked => {
                    windows = false;
                    continue;
                }
                Err(Refused::Unknown(why) | Refused::Failed(why)) => return Err(why),
            };
            if wrote < blocks {
                if marked {
                    // all of this age
                    marked = false;
                    age += 1;
                } else {
                    window += plan::WINDOW_PAGES;
                    since_wrote = if wrote > 0 {
                        0
                    } else {
                        since_wrote + plan::WINDOW_PAGES
                    };
                }
            }
            if wrote > 0 {
                // In small parts, so a signal is not kept waiting.
                let mut rest = plan::pause_ms(level, self.sys.now_ms() - before);
                while rest > 0 && !self.sys.stopped() {
                    self.sys.sleep_ms(rest.min(200));
                    rest -= 200;
                }
            }
        }
    }

    // ---- Bringing everything back ----

    fn swap_off(&mut self) -> Done {
        // It is the one to go when the memory does not suffice; the kernel then keeps the area in use.
        let _ = self.sys.write(OOM_SCORE, "1000");
        let outcome = self.sys.swap_off();
        let _ = self.sys.write(OOM_SCORE, "-1000");
        match outcome {
            Err(EINVAL) => {} // not in use
            other => other.doing("swapoff")?,
        }
        self.now.on = false;
        Ok(())
    }

    /// Reads everything back, deletes the file and starts afresh with a new key.
    pub fn fold(&mut self) -> Done {
        self.look()?;
        self.mend()?;
        if self.now.on {
            self.swap_off()?;
        }
        self.tear_down()?;
        self.build()
    }

    /// The cover and the folder go. An error is why the folder stays.
    fn uncover(&mut self) -> Done<Outcome> {
        self.sys
            .uncover(&self.now.drive)
            .doing("taking off the cover")?;
        if self.open_drive().is_err() {
            return Ok(Ok(()));
        }
        Ok(match self.sys.remove_folder() {
            Err(ENOENT | ENOTEMPTY | EEXIST) => Ok(()),
            other => other,
        })
    }

    fn let_drive_go(&mut self) -> Done {
        self.now.drive.clear();
        self.drive_open = false;
        self.write_note()
    }

    /// As [`Self::fold`], and lets the drive go: the cover and the folder too.
    pub fn release(&mut self) -> Done {
        self.look()?;
        self.mend()?;
        if self.now.file > 0 {
            if self.now.used_blocks == 0 {
                self.shrink(0)?;
                self.now.peak_blocks = 0;
            } else {
                self.swap_off()?;
                self.tear_down()?;
                self.build()?;
            }
        }
        if self.now.drive.is_empty() {
            return Ok(());
        }
        if let Err(e) = self.uncover()? {
            self.note = format!("the folder stays: {}", strerror(e)).into();
        }
        self.let_drive_go()
    }

    /// The end: everything goes.
    pub fn off(&mut self) -> Done {
        self.look()?;
        if self.now.on {
            self.swap_off()?;
        }
        self.tear_down()?;
        if self.now.drive.is_empty() {
            return Ok(());
        }
        self.uncover()?.doing("deleting the folder")?;
        self.let_drive_go()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn numbers_end_where_a_stream_would() {
        for (text, want) in [
            ("", &[][..]),
            ("  8192 1 -3 +4\n", &[8192, 1, -3, 4]),
            ("1 2x 3", &[1, 2]),
            ("5-6", &[5, -6]),
            ("7 - 8", &[7]),
            ("9 9223372036854775808 1", &[9]),
            ("9223372036854775807", &[i64::MAX]),
        ] {
            assert_eq!(numbers(text.as_bytes()), want, "{text:?}");
        }
    }
}
