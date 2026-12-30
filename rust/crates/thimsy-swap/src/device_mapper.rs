// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Device mapper, asked directly (the image has no dmsetup): the swap file's encryption (sys.rs) and thimsy-session's
//! programs, whose files on the games drive are checked as they are read (its io/program_mounts.rs). ENXIO when there
//! is no such device, or no device mapper.

use std::ffi::c_ulong;
use std::fs::{File, OpenOptions};
use std::mem::offset_of;

use thimsy_base::show;
use thimsy_base::sys::{EIO, ENOSPC};

use crate::calls::{self, DmIoctl, DmNameList, DmTargetSpec};
pub use crate::calls::{DM_READONLY_FLAG as READ_ONLY, DM_SECURE_DATA_FLAG as SECRET};
use crate::sys::{ENXIO, Outcome};

/// One line of a table, in sectors of 512 bytes.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct DmTarget {
    pub start: u64,
    pub length: u64,
    pub kind: String,
    pub params: String,
}

#[derive(Clone, Debug, Default)]
pub struct DmInfo {
    pub major: u32,
    pub minor: u32,
    /// The live one; from [`DeviceMapper::status`] with each target's status line for its parameters
    pub table: Vec<DmTarget>,
    /// Another waits to take its place.
    pub loaded: bool,
}

/// Opened with the first request.
#[derive(Default)]
pub struct DeviceMapper(Option<File>);

impl DeviceMapper {
    fn control(&mut self, call: c_ulong, request: &mut [u8]) -> Outcome {
        if self.0.is_none() {
            let mut options = OpenOptions::new();
            self.0 = options
                .read(true)
                .write(true)
                .open("/dev/mapper/control")
                .ok();
        }
        // No device mapper, so no device either.
        calls::device_mapper(self.0.as_ref().ok_or(ENXIO)?, call, request)
    }

    /// `flags`: 0 or [`READ_ONLY`].
    pub fn create(&mut self, name: &str, flags: u32) -> Outcome {
        self.control(calls::DM_DEV_CREATE, &mut request(name, flags))
    }

    /// `flags`: [`READ_ONLY`], and [`SECRET`] for a table that names a key: the kernel wipes its copy.
    pub fn load(&mut self, name: &str, table: &[DmTarget], flags: u32) -> Outcome {
        self.control(calls::DM_TABLE_LOAD, &mut load_request(name, table, flags))
    }

    /// Takes the waiting table into use: the device pauses, changes and goes on inside this one call. No file system on
    /// it is frozen for that.
    pub fn resume(&mut self, name: &str) -> Outcome {
        let mut request = request(name, calls::DM_SKIP_LOCKFS_FLAG);
        self.control(calls::DM_DEV_SUSPEND, &mut request)
    }

    /// Drops the waiting table.
    pub fn clear(&mut self, name: &str) -> Outcome {
        self.control(calls::DM_TABLE_CLEAR, &mut request(name, 0))
    }

    /// `deferred`: the device goes with whoever has it open last, and this succeeds.
    pub fn remove(&mut self, name: &str, deferred: bool) -> Outcome {
        let flags = if deferred {
            calls::DM_DEFERRED_REMOVE
        } else {
            0
        };
        self.control(calls::DM_DEV_REMOVE, &mut request(name, flags))
    }

    pub fn table(&mut self, name: &str) -> Outcome<DmInfo> {
        self.ask(name, calls::DM_STATUS_TABLE_FLAG)
    }

    /// How the device's targets are, in their own words. What was written to it is not waited for.
    pub fn status(&mut self, name: &str) -> Outcome<DmInfo> {
        self.ask(name, calls::DM_NOFLUSH_FLAG)
    }

    fn ask(&mut self, name: &str, flags: u32) -> Outcome<DmInfo> {
        let mut b = request(name, flags);
        b.resize(16384, 0);
        self.control(calls::DM_TABLE_STATUS, &mut b)?;
        read_info(&b).ok_or(EIO)
    }

    /// Every device's name.
    pub fn list(&mut self) -> Outcome<Vec<String>> {
        let mut b = request("", 0);
        b.resize(65536, 0);
        self.control(calls::DM_LIST_DEVICES, &mut b)?;
        read_names(&b).ok_or(ENOSPC)
    }
}

// ---- The requests ----

fn put(request: &mut [u8], place: usize, bytes: &[u8]) {
    request[place..place + bytes.len()].copy_from_slice(bytes);
}

fn number<const N: usize>(answer: &[u8], place: usize) -> Option<[u8; N]> {
    answer.get(place..place + N)?.try_into().ok()
}

fn u32_at(answer: &[u8], place: usize) -> Option<u32> {
    number(answer, place).map(u32::from_ne_bytes)
}

fn u64_at(answer: &[u8], place: usize) -> Option<u64> {
    number(answer, place).map(u64::from_ne_bytes)
}

/// C's text at the start of `bytes`.
fn text(bytes: &[u8]) -> String {
    show(bytes).into_owned()
}

/// The start of a request about the device NAME, whose own names are short.
fn request(name: &str, flags: u32) -> Vec<u8> {
    let mut b = vec![0; size_of::<DmIoctl>()];
    // The oldest interface: nothing newer is needed.
    put(
        &mut b,
        offset_of!(DmIoctl, version),
        &calls::DM_VERSION_MAJOR.to_ne_bytes(),
    );
    let size = size_of::<DmIoctl>() as u32;
    put(&mut b, offset_of!(DmIoctl, data_start), &size.to_ne_bytes());
    put(&mut b, offset_of!(DmIoctl, flags), &flags.to_ne_bytes());
    put(&mut b, offset_of!(DmIoctl, name), name.as_bytes());
    b
}

/// The request that loads a table: each line with its parameters, a NUL and what fills it up to 8 bytes.
fn load_request(name: &str, table: &[DmTarget], flags: u32) -> Vec<u8> {
    let mut b = request(name, flags);
    put(
        &mut b,
        offset_of!(DmIoctl, target_count),
        &(table.len() as u32).to_ne_bytes(),
    );
    for target in table {
        let params = (target.params.len() + 1).next_multiple_of(8);
        let mut line = vec![0; size_of::<DmTargetSpec>() + params];
        let next = line.len() as u32;
        put(
            &mut line,
            offset_of!(DmTargetSpec, sector_start),
            &target.start.to_ne_bytes(),
        );
        put(
            &mut line,
            offset_of!(DmTargetSpec, length),
            &target.length.to_ne_bytes(),
        );
        put(
            &mut line,
            offset_of!(DmTargetSpec, next),
            &next.to_ne_bytes(),
        );
        put(
            &mut line,
            offset_of!(DmTargetSpec, target_type),
            target.kind.as_bytes(),
        );
        put(
            &mut line,
            size_of::<DmTargetSpec>(),
            target.params.as_bytes(),
        );
        b.extend(line);
    }
    b
}

/// What the kernel answered of a device's table.
fn read_info(answer: &[u8]) -> Option<DmInfo> {
    let (major, minor) = major_minor(u64_at(answer, offset_of!(DmIoctl, dev))?);
    let start = u32_at(answer, offset_of!(DmIoctl, data_start))? as usize;
    let count = u32_at(answer, offset_of!(DmIoctl, target_count))?;
    let flags = u32_at(answer, offset_of!(DmIoctl, flags))?;
    let mut table = vec![];
    let mut at = start;
    for _ in 0..count {
        let Some(line) = answer
            .get(at..)
            .filter(|line| line.len() > size_of::<DmTargetSpec>())
        else {
            break;
        };
        let (spec, params) = line.split_at(size_of::<DmTargetSpec>());
        table.push(DmTarget {
            start: u64_at(spec, offset_of!(DmTargetSpec, sector_start))?,
            length: u64_at(spec, offset_of!(DmTargetSpec, length))?,
            kind: text(&spec[offset_of!(DmTargetSpec, target_type)..]),
            params: text(params),
        });
        // Counted from the first line, unlike in a request.
        at = start + u32_at(spec, offset_of!(DmTargetSpec, next))? as usize;
    }
    Some(DmInfo {
        major,
        minor,
        table,
        loaded: flags & calls::DM_INACTIVE_PRESENT_FLAG != 0,
    })
}

/// The devices that the kernel lists. None when there are more than the answer has room for.
fn read_names(answer: &[u8]) -> Option<Vec<String>> {
    if u32_at(answer, offset_of!(DmIoctl, flags))? & calls::DM_BUFFER_FULL_FLAG != 0 {
        return None;
    }
    let mut names = vec![];
    let mut at = u32_at(answer, offset_of!(DmIoctl, data_start))? as usize;
    while let Some(entry) = answer.get(at..)
        && let Some(device) = u64_at(entry, offset_of!(DmNameList, dev))
        && let Some(next) = u32_at(entry, offset_of!(DmNameList, next))
        && device != 0
    // there is no device at all
    {
        names.push(text(&entry[offset_of!(DmNameList, name)..]));
        if next == 0 {
            break;
        }
        at += next as usize;
    }
    Some(names)
}

/// glibc's major() and minor().
pub fn major_minor(device: u64) -> (u32, u32) {
    let major = (device >> 8 & 0xfff) | (device >> 32 & 0xffff_f000);
    let minor = (device & 0xff) | (device >> 12 & 0xffff_ff00);
    (major as u32, minor as u32)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_table_as_device_mapper_reads_it() {
        let line = |start, kind: &str, params: &str| DmTarget {
            start,
            length: 8,
            kind: kind.into(),
            params: params.into(),
        };
        let b = load_request(
            "thimsy-swap-room",
            &[line(0, "linear", "7:6 0"), line(8, "error", "12345678")],
            SECRET,
        );
        assert_eq!(b.len(), 312 + 40 + 8 + 40 + 16); // each text's NUL counted, up to eight bytes
        assert_eq!(&b[..12], [4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]);
        assert_eq!(u32_at(&b, 16), Some(312));
        assert_eq!(u32_at(&b, 20), Some(2));
        assert_eq!(u32_at(&b, 28), Some(0x8000));
        assert_eq!(&b[48..65], b"thimsy-swap-room\0");
        assert_eq!((u64_at(&b, 312), u64_at(&b, 320)), (Some(0), Some(8)));
        assert_eq!(
            (u32_at(&b, 332), u32_at(&b, 360 + 20)),
            (Some(48), Some(56))
        );
        assert_eq!(&b[336..343], b"linear\0");
        assert_eq!(&b[352..360], b"7:6 0\0\0\0");
        assert_eq!(&b[400..], b"12345678\0\0\0\0\0\0\0\0");
    }

    /// An answer as the kernel gives it: "next" counts from the first line there.
    fn answer() -> Vec<u8> {
        let mut b = request("thimsy-swap-room", calls::DM_INACTIVE_PRESENT_FLAG);
        put(&mut b, 20, &2u32.to_ne_bytes());
        put(&mut b, 40, &(253u64 << 8 | 3).to_ne_bytes());
        for (start, next, kind, params) in [(0u64, 48u32, "linear", "7:6 0"), (8, 104, "error", "")]
        {
            let mut line = vec![0; 48];
            put(&mut line, 0, &start.to_ne_bytes());
            put(&mut line, 8, &8u64.to_ne_bytes());
            put(&mut line, 20, &next.to_ne_bytes());
            put(&mut line, 24, kind.as_bytes());
            put(&mut line, 40, params.as_bytes());
            b.extend(line);
        }
        b
    }

    #[test]
    fn a_table_that_device_mapper_gives_back() {
        let b = answer();
        let info = read_info(&b).expect("an answer");
        assert_eq!((info.major, info.minor, info.loaded), (253, 3, true));
        let lines: Vec<_> = info
            .table
            .iter()
            .map(|t| (t.start, &t.kind[..], &t.params[..]))
            .collect();
        assert_eq!(lines, [(0, "linear", "7:6 0"), (8, "error", "")]);
        // Cut short anywhere, it is a shorter table or none, never a panic.
        for length in 0..b.len() {
            let lines = read_info(&b[..length]).map(|info| info.table.len());
            assert_eq!(
                lines,
                (length >= 48).then_some(usize::from(length > 352) + usize::from(length > 400))
            );
        }
        let mut b = answer();
        put(&mut b, 16, &u32::MAX.to_ne_bytes());
        assert_eq!(read_info(&b).map(|info| info.table.len()), Some(0));
    }

    #[test]
    fn a_devices_two_numbers() {
        assert_eq!(major_minor(179 << 8 | 5), (179, 5));
        // makedev(0x12345678, 0x9abcdef0)
        assert_eq!(
            major_minor(0x1234_59ab_cde6_78f0),
            (0x1234_5678, 0x9abc_def0)
        );
    }

    #[test]
    fn what_each_request_asks_for() {
        assert_eq!(u32_at(&request("a", READ_ONLY), 28), Some(1));
        let line = DmTarget {
            start: 0,
            length: 8,
            kind: "verity".into(),
            params: "1".into(),
        };
        let b = load_request("a", &[line], READ_ONLY);
        assert_eq!((u32_at(&b, 28), u32_at(&b, 20)), (Some(1), Some(1)));
        // Without device mapper there is no device either.
        let mut none = DeviceMapper(None);
        if !std::path::Path::new("/dev/mapper/control").exists() {
            assert_eq!(none.create("a", 0), Err(ENXIO));
            assert_eq!(none.list().err(), Some(ENXIO));
        }
    }

    #[test]
    fn the_names_that_device_mapper_gives() {
        let entry = |device: u64, next: u32, name: &str| {
            let mut entry = vec![0; next.max(32) as usize];
            put(&mut entry, 0, &device.to_ne_bytes());
            put(&mut entry, 8, &next.to_ne_bytes());
            put(&mut entry, 12, name.as_bytes());
            entry
        };
        let list = |flags, entries: &[Vec<u8>]| [request("", flags), entries.concat()].concat();
        let two = list(
            0,
            &[entry(253 << 8, 40, "thimsy-prog-1"), entry(5, 0, "other")],
        );
        assert_eq!(
            read_names(&two),
            Some(vec!["thimsy-prog-1".into(), "other".into()])
        );
        assert_eq!(read_names(&list(0, &[entry(0, 0, "")])), Some(vec![]));
        assert_eq!(read_names(&list(calls::DM_BUFFER_FULL_FLAG, &[])), None);
        // Cut short anywhere, or with a step out of the answer: fewer names, never a panic.
        for length in 32..two.len() {
            assert!(read_names(&two[..length]).is_some_and(|names| names.len() <= 2));
        }
        let far = list(0, &[entry(5, u32::MAX, "far")[..32].to_vec()]);
        assert_eq!(read_names(&far), Some(vec!["far".into()]));
    }
}
