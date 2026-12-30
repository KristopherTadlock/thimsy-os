// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A kernel in memory that checks what the real one would not forgive: a block written past what the room, the loop
//! device or the file has, a file cut or deleted while blocks in it are used, a device left behind.

use std::collections::{BTreeMap, BTreeSet, HashMap};

use nano_rules::swap_plan::{GIB, MIB};
use thimsy_base::number::exact;
use thimsy_base::sys::{
    EBADF, EBUSY, EEXIST, EINTR, EINVAL, EIO, ENOENT, ENOMEM, ENOSPC, ENOTEMPTY, EROFS,
};

use crate::stack::{CRYPT, ROOM};
use crate::sys::{DmInfo, DmTarget, EMEDIUMTYPE, ENXIO, Outcome, Space, SwapSys};

const ENODEV: i32 = 19;
const ERANGE: i32 = 34;
const ENOKEY: i32 = 126;

/// What a program that is ended unwinds with.
pub struct Killed;

#[derive(Clone)]
pub struct Page {
    /// when it was last touched, in kernel seconds
    used: i64,
    /// on the card; None: in memory
    pub block: Option<i64>,
    idle: bool,
}

#[derive(Clone, Default)]
pub struct Dm {
    minor: u32,
    live: Option<Vec<DmTarget>>,
    pub waiting: Option<Vec<DmTarget>>,
}

#[derive(Clone)]
pub struct FakeKernel {
    // ---- What the tests set ----
    pub mem_total: i64,
    /// without what writing frees
    pub available: i64,
    /// what a page leaves in memory when it goes to the card
    pub freed_per_page: i64,
    pub cpuinfo: &'static str,
    pub drive: Space,
    pub exfat: bool,
    pub read_only: bool,
    pub has_backing: bool,
    pub knows_ages: bool,
    pub knows_ranges: bool,
    pub has_zram: bool,
    pub has_dm: bool,
    pub has_compressed_writeback: bool,
    pub reserves_block_0: bool,
    pub knows_lz4: bool,
    pub dm_crypt_works: bool,
    pub card_fails: bool,
    pub swap_off_fails: bool,
    pub busy: bool,
    pub uncovered_by: &'static str,
    /// so many switches end with EINTR
    pub fail_eintr: u32,
    kernel_seconds: i64,
    /// The program ends after so many changing calls.
    pub kill_after: Option<u32>,
    pub stop_after_writes: Option<u32>,
    /// After so many changing calls one does nothing but fail with this error.
    pub refuse: Option<(u32, i32)>,
    /// exFAT may cut a file back when another user of it closes it.
    pub file_stays_at: Option<i64>,

    // ---- What is there ----
    pub zram: HashMap<&'static str, String>,
    pub disksize: i64,
    pub backing: String,
    pub limit: i64,
    pub limit_on: bool,
    pub pages: Vec<Page>,
    pub blocks: BTreeSet<i64>,
    /// No free block is below it.
    lowest: i64,
    pub written: i64,
    pub swapped: bool,
    header: bool,
    pub header_page: bool,
    pub dm: BTreeMap<String, Dm>,
    pub folder: bool,
    pub hidden: bool,
    pub covered: bool,
    file_open: bool,
    /// its size
    pub file: Option<i64>,
    /// None: free
    pub loop_size: Option<i64>,
    /// by the program
    loop_held: bool,
    pub keys: HashMap<String, usize>,
    pub note: Option<String>,
    pub clock: i64,
    pub log: Vec<String>,
    /// what the real kernel would have punished
    pub broken: Vec<String>,
}

impl Default for FakeKernel {
    fn default() -> Self {
        Self {
            mem_total: 2 * GIB,
            available: 100 * MIB,
            freed_per_page: 2048,
            cpuinfo: "processor : 0\nFeatures : fp asimd aes pmull\n",
            drive: Space {
                total: 100 * GIB,
                free: 50 * GIB,
            },
            exfat: true,
            read_only: false,
            has_backing: true,
            knows_ages: true,
            knows_ranges: true,
            has_zram: true,
            has_dm: true,
            has_compressed_writeback: true,
            reserves_block_0: false,
            knows_lz4: true,
            dm_crypt_works: true,
            card_fails: false,
            swap_off_fails: false,
            busy: false,
            uncovered_by: "",
            fail_eintr: 0,
            kernel_seconds: 100_000,
            kill_after: None,
            stop_after_writes: None,
            refuse: None,
            file_stays_at: None,
            zram: HashMap::from([("comp_algorithm", "lzo-rle".into())]),
            disksize: 0,
            backing: String::new(),
            limit: -1,
            limit_on: false,
            pages: vec![],
            blocks: BTreeSet::new(),
            lowest: 0,
            written: 0,
            swapped: false,
            header: false,
            header_page: false,
            dm: BTreeMap::new(),
            folder: false,
            hidden: false,
            covered: false,
            file_open: false,
            file: None,
            loop_size: None,
            loop_held: false,
            keys: HashMap::new(),
            note: None,
            clock: 0,
            log: vec![],
            broken: vec![],
        }
    }
}

fn number(text: &str) -> i64 {
    exact(text.as_bytes()).expect("the program writes a number")
}

impl FakeKernel {
    pub fn touch_pages(&mut self, n: usize, age: i64) {
        let used = self.kernel_seconds - age;
        let page = || Page {
            used,
            block: None,
            idle: false,
        };
        self.pages.extend(std::iter::repeat_with(page).take(n));
    }

    pub fn on_card(&self) -> i64 {
        self.blocks.len() as i64
    }

    /// The program reads the first `n` pages back, as a game that touches them would.
    pub fn bring_back(&mut self, n: usize) {
        for page in self.pages.iter_mut().take(n) {
            if let Some(block) = page.block.take() {
                self.blocks.remove(&block);
                self.lowest = self.lowest.min(block);
            }
            page.used = self.kernel_seconds;
            page.idle = false;
        }
    }

    pub fn free_pages(&mut self, n: usize) {
        self.bring_back(n);
        self.pages.drain(..n.min(self.pages.len()));
    }

    pub fn room_bytes(&self) -> i64 {
        let live = self.dm.get(ROOM).and_then(|dm| dm.live.as_ref()?.first());
        live.filter(|part| part.kind == "linear")
            .map_or(0, |part| part.length as i64 * 512)
    }

    /// The program's own hold on things goes with it.
    pub fn program_ends(&mut self) {
        self.file_open = false;
        self.loop_held = false;
        self.keys.clear();
        self.settle();
        self.kill_after = None;
        self.refuse = None;
    }

    pub fn check(&mut self) {
        let room = self.room_bytes();
        if let Some(last) = self.blocks.last()
            && (last + 1) * 4096 > room
        {
            self.broken.push(format!("block {last} is past the room"));
        }
        if room > 0 && (self.loop_size < Some(room) || self.file < Some(room)) {
            self.broken
                .push("the room is larger than the loop device or the file".into());
        }
        if room > self.mem_total {
            self.broken.push("more than the memory".into());
        }
    }

    fn breaks(&mut self, when: bool, what: &str) {
        if when {
            self.broken.push(what.into());
        }
    }

    /// A call that changes something.
    fn step(&mut self, what: impl Into<String>) -> Outcome {
        let what = what.into();
        match &mut self.kill_after {
            Some(0) => std::panic::resume_unwind(Box::new(Killed)),
            Some(left) => *left -= 1,
            None => {}
        }
        self.log.push(what);
        match &mut self.refuse {
            Some((0, error)) => {
                let error = *error;
                self.refuse = None;
                return Err(error);
            }
            Some((left, _)) => *left -= 1,
            None => {}
        }
        Ok(())
    }

    /// The loop device goes when nothing holds it.
    fn settle(&mut self) {
        let mut tables = self
            .dm
            .values()
            .flat_map(|dm| [&dm.live, &dm.waiting])
            .flatten()
            .flatten();
        if !self.loop_held && !tables.any(|part| part.kind == "linear") {
            self.loop_size = None;
        }
    }

    fn dm(&mut self, name: &str) -> Outcome<&mut Dm> {
        self.dm.get_mut(name).ok_or(ENXIO)
    }

    fn writeback(&mut self, what: &str) -> Outcome {
        if self.backing.is_empty() {
            return Err(ENODEV);
        }
        let area = self.disksize / 4096;
        let range = what.strip_prefix("page_indexes=");
        let (from, to) = match range {
            Some(_) if !self.knows_ranges => return Err(EINVAL),
            Some(range) => {
                let (from, last) = range.split_once('-').ok_or(EINVAL)?;
                (number(from), number(last) + 1)
            }
            None if what == "idle" => (0, self.pages.len() as i64),
            None => return Err(EINVAL),
        };
        if range.is_some() && to > area {
            return Err(ERANGE);
        }
        let mut result = Ok(());
        let was = self.written;
        for i in from as usize..self.pages.len().min(to as usize) {
            if self.pages[i].block.is_some() || (range.is_none() && !self.pages[i].idle) {
                continue;
            }
            if self.limit_on && self.limit <= 0 {
                result = Err(EIO);
                break;
            }
            if self.card_fails {
                result = Err(EIO);
                continue;
            }
            let mut block = self.lowest.max(self.reserves_block_0.into());
            while self.blocks.contains(&block) {
                block += 1;
            }
            self.lowest = block + 1;
            if block >= area {
                return Err(ENOSPC);
            }
            self.blocks.insert(block);
            self.pages[i].block = Some(block);
            self.pages[i].idle = false;
            self.written += 1;
            self.limit -= 1;
        }
        self.clock += 50;
        if let Some(left) = &mut self.stop_after_writes
            && *left > 0
            && was != self.written
        {
            *left -= 1;
        }
        self.check();
        result
    }
}

fn name_of(path: &str) -> &str {
    path.rsplit('/').next().unwrap_or(path)
}

impl SwapSys for FakeKernel {
    fn read(&mut self, path: &str) -> Outcome<Vec<u8>> {
        let text = match path {
            "/proc/meminfo" => {
                let available = self.available + self.written * self.freed_per_page;
                let (total, available) = (self.mem_total / 1024, available / 1024);
                format!(
                    "MemTotal:       {total} kB\nMemFree: 1 kB\nMemAvailable:   {available} kB\n"
                )
            }
            "/proc/cpuinfo" => self.cpuinfo.into(),
            "/proc/swaps" => {
                let area = "/dev/zram0                              partition\t1\t0\t-2\n";
                format!(
                    "Filename\t\tType\t\tSize\n{}",
                    if self.swapped { area } else { "" }
                )
            }
            _ if !self.has_zram => return Err(ENOENT),
            _ => match name_of(path) {
                "disksize" => format!("{}\n", self.disksize),
                "backing_dev" if !self.has_backing => return Err(ENOENT),
                "backing_dev" if self.backing.is_empty() => "none\n".into(),
                "backing_dev" => format!("{}\n", self.backing),
                "mm_stat" => {
                    let held = (self.pages.len() - self.blocks.len()) as i64;
                    let stored = self.pages.len() * 4096;
                    format!("  {stored} 1 {} 0 0 0 0 0 0\n", held * self.freed_per_page)
                }
                "bd_stat" => format!("  {} 0 {}\n", self.blocks.len(), self.written),
                _ => return Err(ENOENT),
            },
        };
        Ok(text.into())
    }

    fn write(&mut self, path: &str, text: &str) -> Outcome {
        self.step(format!("write {path} {text}"))?;
        if path.starts_with("/proc/") {
            return Ok(());
        }
        if !self.has_zram {
            return Err(ENOENT);
        }
        let init = self.disksize > 0;
        match name_of(path) {
            "comp_algorithm" | "compressed_writeback" | "backing_dev" | "disksize" if init => {
                return Err(EBUSY);
            }
            "comp_algorithm" if !self.knows_lz4 => return Err(EINVAL),
            "comp_algorithm" => drop(self.zram.insert("comp_algorithm", text.into())),
            "compressed_writeback" if !self.has_compressed_writeback => return Err(ENOENT),
            "compressed_writeback" => drop(self.zram.insert("compressed_writeback", text.into())),
            "backing_dev" => {
                let crypt = self
                    .dm
                    .get(CRYPT)
                    .filter(|dm| dm.live.is_some())
                    .ok_or(ENOENT)?;
                if text != format!("/dev/dm-{}", crypt.minor) {
                    return Err(ENOENT);
                }
                self.backing = text.into();
            }
            "writeback_limit_enable" => self.limit_on = text == "1",
            "writeback_limit" => self.limit = number(text),
            "disksize" => self.disksize = number(text),
            "reset" => {
                if self.swapped || self.busy {
                    return Err(EBUSY);
                }
                self.pages.clear();
                self.blocks.clear();
                (self.disksize, self.written, self.lowest) = (0, 0, 0);
                self.backing.clear();
                self.limit_on = false;
                (self.header, self.header_page) = (false, false);
                self.zram = HashMap::from([("comp_algorithm", "lzo-rle".into())]);
            }
            "idle" if text == "all" => {
                for page in &mut self.pages {
                    page.idle = page.block.is_none();
                }
            }
            "idle" if !self.knows_ages => return Err(EINVAL),
            "idle" => {
                let since = self.kernel_seconds - number(text);
                if since > 0 {
                    for page in &mut self.pages {
                        page.idle = page.block.is_none() && page.used < since;
                    }
                }
            }
            "writeback" => return self.writeback(text),
            _ => return Err(ENOENT),
        }
        Ok(())
    }

    fn dm_create(&mut self, name: &str) -> Outcome {
        self.step(format!("create {name}"))?;
        if !self.has_dm {
            return Err(ENXIO);
        }
        if self.dm.contains_key(name) {
            return Err(EBUSY);
        }
        let minor = if name == ROOM { 3 } else { 4 };
        let device = Dm {
            minor,
            ..Dm::default()
        };
        self.dm.insert(name.into(), device);
        Ok(())
    }

    fn dm_load(&mut self, name: &str, table: &[DmTarget]) -> Outcome {
        let lines = table
            .iter()
            .map(|t| format!(" [{} {} {} {}]", t.start, t.length, t.kind, t.params));
        self.step(format!("load {name}{}", lines.collect::<String>()))?;
        self.dm(name)?;
        if name == CRYPT {
            if !self.dm_crypt_works {
                return Err(EINVAL);
            }
            let (before, after) = table[0].params.split_once(":logon:").ok_or(EINVAL)?;
            let key = after.split(' ').next().unwrap_or_default();
            let bytes = self.keys.get(key).ok_or(ENOKEY)?;
            if !before.ends_with(&format!(":{bytes}")) {
                return Err(EINVAL);
            }
        }
        let mut next = 0;
        for part in table {
            if part.start != next || part.length == 0 || !part.length.is_multiple_of(8) {
                return Err(EINVAL);
            }
            next += part.length;
            if part.kind == "linear" && self.loop_size < Some(part.length as i64 * 512) {
                return Err(EINVAL);
            }
        }
        self.dm(name)?.waiting = Some(table.to_vec());
        Ok(())
    }

    fn dm_switch(&mut self, name: &str) -> Outcome {
        self.step(format!("switch {name}"))?;
        self.dm(name)?;
        if self.fail_eintr > 0 {
            self.fail_eintr -= 1;
            return Err(EINTR);
        }
        let dm = self.dm(name)?;
        if let Some(table) = dm.waiting.take() {
            dm.live = Some(table);
        }
        self.settle();
        self.check();
        Ok(())
    }

    fn dm_clear(&mut self, name: &str) -> Outcome {
        self.step(format!("clear {name}"))?;
        self.dm(name)?.waiting = None;
        self.settle();
        Ok(())
    }

    fn dm_remove(&mut self, name: &str) -> Outcome {
        self.step(format!("remove {name}"))?;
        self.dm(name)?;
        let under_crypt = self.dm.get(CRYPT).is_some_and(|dm| dm.live.is_some());
        if (name == CRYPT && !self.backing.is_empty()) || (name == ROOM && under_crypt) {
            return Err(EBUSY);
        }
        self.dm.remove(name);
        self.settle();
        Ok(())
    }

    fn dm_info(&mut self, name: &str) -> Outcome<DmInfo> {
        let dm = self.dm(name)?;
        Ok(DmInfo {
            major: 253,
            minor: dm.minor,
            table: dm.live.clone().unwrap_or_default(),
            loaded: dm.waiting.is_some(),
        })
    }

    fn make_key(&mut self, description: &str, bytes: usize) -> Outcome {
        self.step(format!("key {description}"))?;
        self.keys.insert(description.into(), bytes);
        Ok(())
    }

    fn drop_key(&mut self) {
        self.keys.clear();
    }

    fn open_drive(&mut self, _: &[u8]) -> Outcome {
        self.exfat.then_some(()).ok_or(EMEDIUMTYPE)
    }

    fn space(&mut self) -> Outcome<Space> {
        Ok(Space {
            total: self.drive.total,
            free: self.drive.free - self.file.unwrap_or(0),
        })
    }

    fn make_folder(&mut self) -> Outcome {
        self.step("folder")?;
        if self.read_only {
            return Err(EROFS);
        }
        (self.folder, self.hidden) = (true, true);
        Ok(())
    }

    fn remove_folder(&mut self) -> Outcome {
        self.step("no folder")?;
        if self.file.is_some() {
            return Err(ENOTEMPTY);
        }
        self.breaks(self.covered, "the folder went under its cover");
        self.folder = false;
        Ok(())
    }

    fn make_file(&mut self) -> Outcome {
        self.step("file")?;
        if self.read_only {
            return Err(EROFS);
        }
        if self.file.is_some() {
            return Err(EEXIST);
        }
        if !self.folder {
            return Err(ENOENT);
        }
        self.breaks(!self.covered, "a file in a folder without its cover");
        self.file = Some(0);
        self.file_open = true;
        Ok(())
    }

    fn open_file(&mut self) -> Outcome {
        self.file.ok_or(ENOENT)?;
        self.file_open = true;
        Ok(())
    }

    fn reserve(&mut self, bytes: i64) -> Outcome {
        self.step(format!("reserve {bytes}"))?;
        if !self.file_open {
            return Err(EBADF);
        }
        if bytes - self.file.unwrap_or(0) > self.drive.free {
            return Err(ENOSPC);
        }
        self.file = self.file.max(Some(self.file_stays_at.unwrap_or(bytes)));
        Ok(())
    }

    fn cut(&mut self, bytes: i64) -> Outcome {
        self.step(format!("cut {bytes}"))?;
        if !self.file_open {
            return Err(EBADF);
        }
        self.breaks(self.room_bytes() > bytes, "the file was cut under the room");
        self.file = Some(bytes);
        Ok(())
    }

    fn file_size(&mut self) -> Outcome<i64> {
        self.file.ok_or(ENOENT)
    }

    fn remove_file(&mut self) -> Outcome {
        self.step("no file")?;
        let in_use = self.room_bytes() > 0 || self.loop_size.is_some();
        self.breaks(self.file.is_some() && in_use, "the file was deleted in use");
        self.file = None;
        self.file_open = false;
        Ok(())
    }

    fn cover(&mut self, _: &[u8]) -> Outcome {
        self.step("cover")?;
        if !self.folder {
            return Err(ENOENT);
        }
        self.covered = true;
        Ok(())
    }

    fn uncover(&mut self, _: &[u8]) -> Outcome {
        self.step("uncover")?;
        self.breaks(self.file.is_some(), "the cover went before the file");
        self.covered = false;
        Ok(())
    }

    fn covered(&mut self) -> Result<(), Vec<u8>> {
        let covered = self.covered && self.uncovered_by.is_empty();
        covered.then_some(()).ok_or(self.uncovered_by.into())
    }

    fn loop_attach(&mut self) -> Outcome<u32> {
        self.step("loop")?;
        if !self.file_open {
            return Err(EBADF);
        }
        self.loop_size = self.file;
        self.loop_held = true;
        Ok(6)
    }

    fn loop_fit(&mut self, minor: u32) -> Outcome {
        self.step("fit")?;
        if minor != 6 || self.loop_size.is_none() {
            return Err(ENXIO);
        }
        self.loop_size = self.file;
        Ok(())
    }

    fn loop_let_go(&mut self) {
        self.loop_held = false;
        self.settle();
    }

    fn loop_bound(&mut self, _: u32) -> bool {
        self.loop_size.is_some()
    }

    fn swap_header(&mut self, bytes: i64) -> Outcome {
        self.step("header")?;
        if bytes != self.disksize {
            return Err(EINVAL);
        }
        (self.header, self.header_page) = (true, true);
        Ok(())
    }

    fn swap_on(&mut self) -> Outcome {
        self.step("swapon")?;
        if !self.header {
            return Err(EINVAL);
        }
        self.swapped = true;
        Ok(())
    }

    fn swap_off(&mut self) -> Outcome {
        self.step("swapoff")?;
        if !self.swapped {
            return Err(EINVAL);
        }
        if self.swap_off_fails {
            return Err(ENOMEM);
        }
        self.pages.clear();
        self.blocks.clear();
        self.lowest = 0;
        self.swapped = false;
        Ok(())
    }

    fn drop_header(&mut self) -> Outcome {
        self.step("no header")?;
        self.header_page = false;
        Ok(())
    }

    fn read_note(&mut self) -> Outcome<Vec<u8>> {
        self.note.clone().map(String::into_bytes).ok_or(ENOENT)
    }

    fn write_note(&mut self, text: &[u8]) -> Outcome {
        self.step("note")?;
        self.note = Some(String::from_utf8_lossy(text).into_owned());
        Ok(())
    }

    fn now_ms(&mut self) -> i64 {
        self.clock
    }

    fn sleep_ms(&mut self, ms: i64) {
        self.clock += ms;
    }

    fn stopped(&mut self) -> bool {
        self.stop_after_writes == Some(0)
    }
}
